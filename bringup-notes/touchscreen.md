# Touchscreen

The touchscreen needs no HAL: the framework reads it as an input device, and
the power HAL arms double tap to wake.

See also: the kernel tree's bringup-notes/touchscreen.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-12-08 `df36962` **README: X9's results, and this round's fixes**
  The white bars' cause and the charging screen, touch at boot, the video
  codecs' missing clock controller and the store's listing, the sensors after
  the SLPI's restarts, the vibrator's effects back to X7's, the PC port's
  type, and the kernel run to build with (86).

- 2026-12-08 `cc9a3fd` **Wake on a double tap, as stock**
  From kernel run 88, the touchscreen follows the panel: with the panel off,
  and the touchscreen a wakeup source (power/wakeup), its controller watches
  for a double tap in its low power mode, as stock's does, and the kernel
  reports one as KEY_WAKEUP, which wakes the tablet.
