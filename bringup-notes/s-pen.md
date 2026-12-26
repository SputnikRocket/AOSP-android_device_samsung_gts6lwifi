# S Pen

The S Pen needs no HAL and no configuration: the kernel's digitizer driver
(`wacom_w9000`) is an input device, a touchscreen with a pen, from which the
framework takes position, pressure, tilt, hovering, the side button and the
eraser for its stylus events. AOSP's defaults show a pointer under a hovering
stylus (`config_enableStylusPointerIcon`).

**Untested on the tablet** so far.

* The kernel says whether the pen is on the tablet's back (`SW_PEN_INSERTED`),
  as on stock. AOSP does nothing with that switch.
* Not there: the pen's Bluetooth button and gestures ("air actions"), for
  which LineageOS has a HAL and an app of its own, writing on the dark screen,
  and updates of the digitizer's firmware.

To check: `adb shell dumpsys input` lists "Wacom W9021 Digitizer", with the
source STYLUS and the device type TOUCH_SCREEN; Developer options, Pointer
location draws its events.

See also: the kernel tree's bringup-notes/s-pen.md, which has the driver's changelog.
