# Secure world

Samsung's trusted applications: keys, Gatekeeper, Widevine and the
fingerprint sensor's. No HAL uses them yet: KeyMint and Gatekeeper are
AOSP's software ones, DRM is ClearKey only, and there is no fingerprint HAL.

**Untested on the tablet** so far: the kernel's driver (`qseecomtee`), and
[qsee-supplicant](../qsee-supplicant/README.md), which serves the
applications their files, with a loader to test them with. None of it starts
at boot.

How stock's libraries talk to the keymaster, Gatekeeper and fingerprint
applications is in [their protocols](trusted-app-protocols.md), with what can
be built from it. The commands of keymaster are still missing: they are in
stock's `libkeymaster_helper.so`. The HALs will be this device's own.
Widevine L1 can't be done: it needs Google's closed library.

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
