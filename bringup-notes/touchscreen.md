# Touchscreen

The touchscreen needs no HAL: the framework reads it as an input device, and
the power HAL arms double tap to wake and the game mode.

Two more of its modes, by properties that init hands to the driver: touches
through gloves and thick screen protectors (Settings, Display, Touch
sensitivity), and one against a monitor's noise, while there is one on the
USB-C port. And a single tap with the screen off shows the lock screen, if
turned on (Settings, System, Gestures, "Tap to check tablet"), through a
sensors sub-HAL ([`sensors/tap`](../sensors/tap)). All to be tested, with a
kernel that has them: `glove_mode`, `external_display` and `single_tap` in
`/sys/bus/i2c/devices/3-0049/`. The controller's firmware may not know the
glove mode: stock never offered it on this tablet.

The kernel reports a contact that the controller takes for a palm as
MT_TOOL_PALM, for which the framework cancels that touch, not the others. With
the S Pen this works (build 181). A finger's touch was lost along with the
palm's; the kernel's driver has a likely fix (to be tested). Also to be tested
in games, for fingers taken for a palm.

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

- 2026-12-28 `762781a` **power: Give the double tap to wake an attribute of its own**
  The touchscreen has to stay a wakeup source for the single tap.

- 2026-12-28 `befa32a` **sensors: Add the touchscreen's single tap, for "Tap to check tablet"**
  Off by default.

- 2026-12-28 `244e764` **Touch through gloves, and beside a monitor**
  A switch in Settings, and the display service's plugin.
