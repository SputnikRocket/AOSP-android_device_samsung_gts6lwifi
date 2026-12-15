# Touchscreen

The touchscreen needs no HAL: the framework reads it as an input device, and
the power HAL arms double tap to wake.

See also: the kernel tree's bringup-notes/touchscreen.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-12-08 `cc9a3fd` **Wake on a double tap, as stock**
  The kernel's touchscreen driver now follows the panel: with the panel off,
  and the touchscreen a wakeup source (power/wakeup), its controller watches
  for a double tap in its low power mode, as stock's does, and the kernel
  reports one as KEY_WAKEUP, which wakes the tablet. Wire AOSP's setting to
  it: config_supportDoubleTapWake shows "Tap to wake" in Settings, on by
  default, and the power manager passes it to the power HAL as its
  DOUBLE_TAP_TO_WAKE mode, which, through powerhint.json, enables the
  touchscreen as a wakeup source while set.
