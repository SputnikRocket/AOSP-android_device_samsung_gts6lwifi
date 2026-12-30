# S Pen

The pen reaches Android in three ways. On 2026-12-30, with kernel build 183,
writing worked, and so did the button held over the dark screen. The pen still
wasn't found over Bluetooth. **To be tested**: the search that starts and stops
the pen's charge, as stock's does (see the kernel's notes).

* **On the screen**, the kernel's digitizer driver (`wacom_w9000`) is an input
  device, a touchscreen with a pen, from which the framework takes position,
  pressure, tilt, hovering, the side button and the eraser for its stylus
  events. AOSP's defaults show a pointer under a hovering stylus
  (`config_enableStylusPointerIcon`).
* **On the dark screen**, the button held over the screen opens the default
  notes app (Settings, Apps, Default apps), also over the lock screen
  (`input/Wacom_W9021_Digitizer.kl`). The pen's double tap does nothing there:
  the digitizer's firmware doesn't report it.
* **In the air**, over Bluetooth. The app in [`spen/`](../spen) finds the pen
  when it is put on the tablet's back, pairs with it and stays connected. It
  has the kernel reset the pen's radio for that, without which a pen that was
  paired with something else, or with stock, isn't found, and then start and
  stop its charge until it shows itself. The
  button's press, double press, hold, and hold with a movement each do what
  Settings, Connected devices, S Pen says. With the camera open, a press takes
  a picture. Bluetooth's page in Settings shows the pen's battery.

What the hardware knows of the pen is in sensors that apps find by their type
([`sensors/spen`](../sensors/spen)). They don't wake the tablet:

| Type | Values |
| --- | --- |
| `com.samsung.sensor.spen_detector` | 1 with the pen on the tablet's back, else 0 |
| `com.samsung.sensor.spen_battery` | The battery's level in percent, -1 while it isn't known, and whether it is charged |
| `com.samsung.sensor.spen_button` | 1 with the button held, else 0 |
| `com.samsung.sensor.spen_motion` | How far the pen moved in the air to the right and up, with its button held |

The pen's position, pressure and tilt are input events only, which go to the
app that is written in. As sensors, any app could read along.

Not there: the pen's raw motion values, whose Bluetooth characteristic
nothing describes, and updates of the digitizer's firmware, which already is
stock's newest (0x402a).

To check:
- `adb shell dumpsys input` lists "Wacom W9021 Digitizer", with the source
  STYLUS and the device type TOUCH_SCREEN; Developer options, Pointer location
  draws its events.
- `adb shell dumpsys package org.gts6lwifi.spen` has BLUETOOTH_SCAN and
  BLUETOOTH_CONNECT with `granted=true`. Without them, which happens after an
  update to a build without a build number (see the README's "Building"), the
  log says so: `adb shell pm grant org.gts6lwifi.spen` and the permission's
  name, for each, then turn Bluetooth off and on.
- `adb shell dumpsys sensorservice` lists the four sensors, and has their last
  events as the pen is put on the back, taken off, and its button pressed.
- Settings, Connected devices, S Pen says "Connected" within a minute of the
  pen being put on the back, with the battery's level. The log has "Found the
  pen", or after 70 seconds that it wasn't found. A pen on the back may drop
  the connection, until it is taken off.
- With the tablet unplugged and asleep: the button held over the screen opens
  the notes app. If watching for it drains the battery, "Use the pen on the
  dark screen" turns it off.

See also: the kernel tree's bringup-notes/s-pen.md, which has the driver's changelog.

## Changelog

- 2026-12-28 `f304b49` **sensors: Expose the S Pen as sensors**
  The pen writes, but the rest of what the hardware knows of it was nowhere
  to be found: Android drops the switch for the pen on the tablet's back,
  and has no place for the pen's battery.

  Add a sub-HAL to the sensors HAL with four sensors: whether the pen is on
  the back, its battery's level and whether it is charged, its button, and
  its movement in the air while the button is held. The kernel's digitizer
  knows the first and the charging. The rest comes from the pen over
  Bluetooth, for which the sub-HAL has a service,
  vendor.gts6lwifi.spen.ISPen. The service also sets whether the pen may be
  charged, and whether it may wake the tablet.

  The pen's position, pressure and tilt stay input events, for the app that
  is written in: as sensors, any app could read along.

- 2026-12-28 `b93e7ca` **spen: Add the S Pen's app**
  Connects to the pen over Bluetooth, as stock does: the pen is found when
  it is put on the tablet's back, paired, and stays connected. Its button
  then does what the user chose in Settings, Connected devices, S Pen, for a
  press, two presses, a hold, and a hold with a movement in one of four
  directions; with the camera open, a press takes a picture. Over the
  screen, the button is left to the app there.

  What the pen reports goes to its sensors, and its battery also to its page
  in Settings, Bluetooth. The protocol is the one LineageOS's SPenActions
  speaks.

  It can also open the notes app when the pen is taken off, and says whether
  the pen may wake the tablet.

- 2026-12-28 `6b1ca97` **input: Open the notes app with the S Pen on the dark screen**
  With the screen off, the kernel reports the pen's button held over it as
  KEY_MEMO, and the pen's double tap as KEY_WAKEUP. Map the first to the
  stylus button with which Android opens the default notes app, also over
  the lock screen, have both wake the tablet, and turn on the default notes
  app, which AOSP leaves off.

- 2026-12-29 `8737c26` **sepolicy: Let Android read the S Pen's battery**
  Android's input service reads the battery of each input device itself, but
  may not read the tablet's (`sysfs_batteryinfo`), whose type the pen's had.
  The pen's now has its own.

- 2026-12-29 `bc3f0f2` **spen: Do without Bluetooth while Android hasn't permitted it**
  In build 179 the app started again five times a second once Bluetooth was
  on, as it had no permission to scan: Android grants it only when a build's
  fingerprint is new, and all builds without a build number have the same.
  The app now does without the connection then, and the README's build
  instructions set a build number.

- 2026-12-29 `cdf08c0` **sensors: Enable the S Pen's wakeup only if it isn't**
  Enabling it again made a wakeup source come and go each time.

- 2026-12-30 `97a8df7` **spen: Find a pen by what it says of its maker, too**
  On the tablet, the app looked for the pen each time it was put on the
  back, and found none. The pen may leave its service out of its
  advertisements, which have Samsung's company ID and a name that stock
  looks for: take either. The kernel now resets the pen's radio before it
  charges it, which takes ten seconds: look for longer. Accept a weaker
  signal, as the tablet lies between its antenna and the pen, and say in the
  log how a search ended.

- 2026-12-30 `f223770` **spen: Read every kind of event in a batch**
  The pen's messages can mix the button with its movements in one batch, and
  name a movement in two ways, by public descriptions of its protocol. The
  app only took one of these, so that it could miss that the button was
  released.

- 2026-12-30 `18f8bb6` **spen: Tell the kernel when the pen was found**
  The kernel now starts and stops the pen's charge over and over once it is
  allowed again, as stock does until the pen shows itself. That would cut
  the pen off while the app connects to it: allow the charge once more when
  the pen is found, which ends the search.

- 2026-12-30 `789c2d0` **spen: Don't promise a double tap of the pen**
  The digitizer's firmware has no message for it, so the kernel no longer
  reports one. The touchscreen's double tap still turns the screen on.
