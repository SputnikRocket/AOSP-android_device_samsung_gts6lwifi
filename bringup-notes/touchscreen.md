# Touchscreen

The touchscreen needs no HAL: the framework reads it as an input device, and
the power HAL arms double tap to wake and the game mode.

The kernel reports a contact that the controller takes for a palm as
MT_TOOL_PALM, for which the framework cancels that touch, not the others. To be
tested, with the S Pen, and in games, for fingers taken for a palm.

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

- 2026-12-15 `01a0723` **power: Stock's touch and launch boosts, game loading, sustained performance**
  - Touch: stock's input booster holds every cluster at 1132.8 MHz or more
  while the screen is touched (its "touch" booster's first stage). The
  interaction hint takes that for all three clusters, in place of the Pixel
  4's 1113.6 and 1286.4 MHz.

- 2026-12-15 `4760b9c` **power: The touchscreen's game mode while a game is in front**
  Samsung's software puts the touchscreen in its game mode, quicker touch
  reports at more power, while a game is in front; LineageOS offers it as the
  high touch polling rate. The kernel driver now has it (game_mode). Android
  tells the power HAL when a game is in front with its GAME mode: the power
  HAL sets the touchscreen's game mode for as long as it lasts.
