# Secure world

Samsung's trusted applications: keys, Gatekeeper, Widevine and the
fingerprint sensor's. This tree has HALs of its own for keys, Gatekeeper
([`keymint/`](../keymint/README.md)) and the sensor
([`fingerprint/`](../fingerprint/README.md)).

**None of it has been tried on the tablet.** So the default is still AOSP's
software KeyMint and Gatekeeper, and no fingerprint sensor;
`GTS6LWIFI_SECURE_KEYS=true` builds in the three HALs, which only work
together. Changing it needs /data erased.

To be tried first, on a debug build without that: whether the applications
load ([how](../qsee-supplicant/README.md#testing)). How they are talked to is in
[their protocols](trusted-app-protocols.md).

## What can't be done, or isn't yet

* **Widevine L1**: stock's DRM service is Google's closed library
  (`libwvhidl.so`, over `liboemcrypto.so` and the trusted application
  `widevine`), licensed to manufacturers. The part that speaks to Google's
  servers has no open version, so there is nothing to write a HAL around, and
  mainline's video decoder and display can't keep pictures in the secure world
  either. Apps get ClearKey only.
* **StrongBox**: stock has a KeyMint in the SoC's secure processor, over
  `libspcom.so`. Mainline has no driver for that processor.
* **Protected confirmation**: needs a display path of the secure world's own.
* **Unlocking while the screen is off**: the light needs the panel on. The
  touchscreen can wake the tablet with a tap, and then the lock screen reads
  the finger.

See also: the kernel tree's bringup-notes/secure-world.md, which has what each feature needs, and the driver's changelog.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-12-26 `5d9eece` **qsee-supplicant: Add upstream's sources**
  An open daemon in place of stock's qseecomd, which serves the applications
  their files, and a loader of applications.

- 2026-12-26 `2e7532d` **qsee-supplicant: Load applications from a directory**
  Samsung's are in one, on the firmware partition.

- 2026-12-26 `462b1f3` **qsee-supplicant: Build it, to test trusted applications with**
  With the kernel's modules for it, the permissions of its devices, and its
  SELinux policy (AOSP's `tee` domain). In userdebug and eng builds only, and
  not started at boot.

- 2026-12-27 `15ef21c`, `878eabb` **bringup-notes: Add the trusted applications' protocols**
  Keys, Gatekeeper and the fingerprint sensor, from stock's libraries.

- 2026-12-28 `30f59ea` **trusted_app: Add a client for the secure world's applications**
  What the HALs share: the connection over the kernel's driver.

- 2026-12-28 `506d0e8` **keymint: Add KeyMint and Gatekeeper on Samsung's trusted application**
  Keys and the screen lock in the secure world, off by default.

- 2026-12-28 `559f1e1` **sepolicy: Give the software KeyMint its serial number back**
  Fixes the one before.

- 2026-12-28 `f3fd045` **trusted_app: Let a command prepare its response**
  The fingerprint application looks for the size of the buffer there.

- 2026-12-28 `c7aed50` **fingerprint: Add the HAL for the sensor under the display**
  Enrolling, unlocking and lockouts that survive a restart.

- 2026-12-28 `6d3e9b0` **fingerprint: Light the finger, and place the sensor on the landscape panel**
  Patches to SystemUI and Settings, and the sensor's place on the panel.
