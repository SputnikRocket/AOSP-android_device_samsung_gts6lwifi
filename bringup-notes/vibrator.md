# Vibrator

This device's vibrator HAL, over the kernel's regulator-haptic, with effect
lengths the coin motor can play.

See also: the kernel tree's bringup-notes/vibrator.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-12-01 `06e6236` **Add a vibrator HAL, over the kernel's force feedback device**
  The vibrator is a linear resonant actuator behind a driver chip that takes a
  PWM: the kernel describes it as pwm-vibrator, a force feedback input device
  whose rumble magnitude sets the PWM's duty cycle. AOSP has no vibrator HAL
  for one, so add one (AIDL, android.hardware.vibrator V4): on and off with a
  completion callback, amplitude control, and tick, click, heavy click and
  double click effects.

- 2026-12-02 `65d3e77` **vibrator: Drive the coin motor**
  The vibrator is a coin motor that a regulator powers, as the kernel now
  describes it, not the linear motor behind a PWM the HAL was written for,
  which didn't move. It has one strength: drop the amplitude control, play
  rumbles at full magnitude, and make the effects long enough for the motor to
  spin up, and shorter for lighter ones.

- 2026-12-02 `1c3b07c` **vibrator: Keep the coin motor on long enough to be felt**
  Long vibrations were strong, but key taps and touch clicks were barely felt:
  at 20 to 30 ms, they ended about as the motor spun up. Lengthen the effects
  (tick 35 ms, click 50 ms, heavy click 70 ms) and keep every pulse, including
  on()'s, at 35 ms or more.

- 2026-12-06 `c9d2761` **vibrator: Play amplitude as length, and make clicks longer**
  Key taps were still a little weak, and the volume steps too strong and too
  long. SystemUI's volume steps are 60 ms of 4 to 20 % amplitude, which the
  HAL, without amplitude control, played at full strength throughout. Report
  amplitude control, and play a short vibration of on() (up to 150 ms) only as
  long as its amplitudes add up to, but for 35 ms at least: a volume step is
  now a 35 ms pulse. Clicks are 60 ms at full strength (51 ms at medium, which
  key taps use), ticks 40 ms and heavy clicks 80 ms.

- 2026-12-07 `546402b` **vibrator: Make the tick longer**
  The tick (40 ms, 35 ms at medium strength) wasn't felt at all, while clicks
  (51 ms at medium strength) were. Make it 55 ms, 46 ms at medium strength.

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

- 2026-12-15 `d90b5b1` **Comments give reasons, not the history that found them**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice, without the history of
  how it was found. Comments only.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.

- 2026-12-24 `c1f3a93` **vibrator: Vibrate for longer than 65 seconds**
  A force feedback effect's length has 16 bits, in milliseconds. Longer ones
  now play until they are stopped.

- 2026-12-24 `9ce019b` **README: Format the sources as AOSP does**
  The lines that had grown past 100 columns, and some alignment. Only white
  space changes.

- 2026-12-25 `72b2deb` **vibrator: A setting for the keyboard's vibration**
  Apart from touch feedback's. The motor is on or off, so there is no
  strength.

- 2026-12-30 `a0d56a5` **vibrator: Refuse strengths that Android doesn't have**
  For VtsHalVibratorTargetTest's InvalidEffectsUnsupported. Its 17 skipped tests
  are for vibrators that play compositions and frequencies: a coin motor can't.
