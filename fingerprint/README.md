# The fingerprint sensor

`IFingerprint` (version 5) for the optical sensor under the display, an Egis
ET713. The picture of the finger never leaves the secure world: Samsung's
trusted application `dualfp` reads the sensor, finds the finger and signs the
token that says so. This service takes the application through its steps, over
the kernel's QSEECOM TEE driver, in the messages that
[the protocol notes](../bringup-notes/trusted-app-protocols.md#fingerprint)
describe. None of stock's libraries is used.

**Not tried on the tablet yet.** It comes with `GTS6LWIFI_SECURE_KEYS=true`
([`keymint/`](../keymint/README.md)) and not without it: `skeymast` checks the
application's tokens, and the software KeyMint couldn't.

## How a finger is read

1. Android waits for a touch on the sensor's place, and SystemUI draws the
   light there. Only then it calls `onUiReady`.
2. The service raises the panel's backlight to its brightest, and gives the
   panel 34 ms for it.
3. The application takes its pictures. As soon as it has them, or the finger
   is gone, the backlight goes back.
4. The application compares. For a match it returns a signed token, for a
   finger that is enrolled its progress.

SystemUI's part is in two patches
([`patches/frameworks/base`](../patches/frameworks/base)): the light, with the
rest of the screen dimmed by as much as the backlight goes up, and the sensor's
place. Android's upright is this panel's landscape, where the sensor is at the
right edge: 2386, 800, not stock's 800, 2386. Settings has one for its enrolling
pages. All three are written against Android 17's sources, and only the light's
new code has been compiled.

The sensor has no driver of its own: the kernel's GPIO aggregator offers its
power and reset lines as a GPIO chip, which only this service opens. The
secure world has the SPI bus. While Android waits for a finger the sensor is
off, as on stock.

## What is kept, and where

| What | Where |
| --- | --- |
| The fingers (four for each user, as on stock), encrypted by the application, and the user's secure ID | `/data/vendor_de/<user>/fpdata` |
| Failed attempts, so that a restart doesn't end a lockout | The same |
| The sensor's calibration, as the application last returned it | `/data/vendor/fingerprint` |
| The factory's calibration, for the first start | Stock's `sec_efs`, mounted read-only and never written |

Five failed attempts in a row are a pause of 30 seconds, and twenty want the
PIN, pattern or password. Only a token for one, signed and at most five
minutes old, ends that.

## Differences from stock

* A lockout survives a restart of the service and of the tablet.
* `detectInteraction` works: Android can tell of a touch while it only takes
  the password.
* No provisioning, sensor test or calibration commands: stock has them for the
  factory, and they could spoil the factory's data.

## Files

| File | What it has |
| --- | --- |
| `Messages`, `Dualfp` | The application's messages, and the connection to it over [`trusted_app/`](../trusted_app) |
| `TokenKey` | The key that tokens are signed with, from `skeymast` through `authhat` to `dualfp`; encrypted all the way |
| `Matcher` | The sequence of enrolling and identifying |
| `Sensor`, `Light`, `Finger` | Power and reset, the backlight, and what Android tells of the touch |
| `Storage`, `Lockout` | What is kept, and the pauses |
| `Worker`, `Session`, `Fingerprint` | The interfaces, and the thread that does their work |

## Testing

First, on a build without it, check that the applications load
([how](../qsee-supplicant/README.md#testing)): `dualfp` and `authhat`, each
while `qsee-app-loader` runs for it. Then, with `GTS6LWIFI_SECURE_KEYS=true`:

```bash
adb logcat -s gts6lwifi-fingerprint gts6lwifi-fingerprint-matcher
adb shell dumpsys fingerprint
```

Set a screen lock, add a finger in the settings, and unlock with it. To look
at if it doesn't work, in this order: that both applications are loaded
(`adb shell "dmesg | grep qsee"`), that the service found the sensor's GPIO
chip, that the application accepted a calibration, and that the light under the
finger is on.

AOSP's test is `VtsHalBiometricsFingerprintTargetTest`.
`gts6lwifi_fingerprint_test` has the unit tests, against a stand-in for the
application.
