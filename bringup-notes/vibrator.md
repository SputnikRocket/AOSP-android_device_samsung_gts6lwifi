# Vibrator

This device's vibrator HAL, over the kernel's regulator-haptic, with effect
lengths the coin motor can play.

See also: the kernel tree's bringup-notes/vibrator.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-12-01 `06e6236` **Add a vibrator HAL, over the kernel's force feedback device**
  The vibrator is a linear resonant actuator behind a driver chip that takes a
  PWM: the kernel describes it as pwm-vibrator, a force feedback input device
  whose rumble magnitude sets the PWM's duty cycle. AOSP has no vibrator HAL
  for one, so add one (AIDL, android.hardware.vibrator V4): on and off with a
  completion callback, amplitude control, and tick, click, heavy click and
  double click effects.

- 2026-12-02 `65d3e77` **vibrator: Drive the coin motor**
  The vibrator is a coin motor that a regulator powers (kernel run 76 on), not
  the linear motor behind a PWM the HAL was written for, which didn't move
  (X3). It has one strength: drop the amplitude control, play rumbles at full
  magnitude, and make the effects long enough for the motor to spin up, and
  shorter for lighter ones.

- 2026-12-02 `1c3b07c` **vibrator: Keep the coin motor on long enough to be felt**
  X4: long vibrations were strong, but key taps and touch clicks barely felt:
  at 20 to 30 ms, they ended about as the motor spun up. Lengthen the effects
  (tick 35 ms, click 50 ms, heavy click 70 ms) and keep every pulse, including
  on()'s, at 35 ms or more.

- 2026-12-06 `c9d2761` **vibrator: Play amplitude as length, and make clicks longer**
  X5: key taps were still a little weak, and the volume steps too strong and
  too long. SystemUI's volume steps are 60 ms of 4 to 20 % amplitude, which
  the HAL, without amplitude control, played at full strength throughout.
  Report amplitude control, and play a short vibration of on() (up to 150 ms)
  only as long as its amplitudes add up to, but for 35 ms at least: a volume
  step is now a 35 ms pulse. Longer vibrations keep their length and rhythm.
  Clicks are 60 ms at full strength (51 ms at medium, which key taps use),
  ticks 40 ms and heavy clicks 80 ms.

- 2026-12-07 `546402b` **vibrator: Make the tick longer**
  In X6, the tick (40 ms, 35 ms at medium strength) wasn't felt at all, while
  clicks (51 ms at medium strength) were. Make it 55 ms, 46 ms at medium
  strength.

- 2026-12-07 `d696004` **vibrator: Stock's effects**
  Samsung's vibrator HAL drives this coin motor with fixed pulses, whatever
  the strength asked: a click, a tick and a heavy click are the motor on for 7
  ms, reported as 17 ms long, and a double click is 10 ms on, 70 ms off and 15
  ms on, reported as 105 ms. It has no thud or pop. Play those, in place of
  this HAL's longer pulses by strength. on() runs the motor for the time
  asked, as stock's does, and amplitude played as length stops the motor no
  sooner than stock's shortest pulse.

- 2026-12-08 `aa461d3` **Revert "vibrator: Stock's effects"**
  This reverts commit d696004ca14aad1be2aab564ed50a29d198bfeba.

- 2026-12-08 `df36962` **README: X9's results, and this round's fixes**
  The white bars' cause and the charging screen, touch at boot, the video
  codecs' missing clock controller and the store's listing, the sensors after
  the SLPI's restarts, the vibrator's effects back to X7's, the PC port's
  type, and the kernel run to build with (86).

- 2026-12-15 `d90b5b1` **Drop test-round and kernel-run references from comments**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice. They no longer cite the
  test rounds or kernel CI runs that found it.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.
