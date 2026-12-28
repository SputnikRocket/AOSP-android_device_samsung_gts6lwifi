# qsee-supplicant

The secure world's trusted applications ask Linux for their files. This
serves them, in place of stock's qseecomd, over the kernel's QSEECOM TEE
driver (`qseecomtee`). It is Dawid Wróbel's
[qsee-supplicant](https://github.com/wrobelda/qsee-supplicant), at commit
`36e06680cf7f690fccbdcd07abc2a64c4bb061d8`: the sources (`src/`, `include/`)
and tests (`tests/`), under its licenses (`LICENSE`, BSD-2-Clause, and for
`include/qsee_protocol.h` `LICENSES/BSD-3-Clause-Clear.txt`), with one change:

* `src/app_loader.c`: the application may be in a directory of the firmware
  path, as Samsung's are.

Two programs, in userdebug and eng builds, and in others with a HAL that uses
them ([keymint/](../keymint/README.md)):

* `/vendor/bin/qsee-supplicant` serves the file requests (listeners 10 and
  0x7000), from `/data/vendor/qsee` only, whatever path an application names.
  It runs as `system` with CAP_SYS_ADMIN, which the kernel's driver asks for,
  in AOSP's `tee` SELinux domain.
* `/vendor/bin/qsee-app-loader` loads an application and keeps it loaded until
  it is stopped.

It doesn't serve the storage's replay protected block (RPMB, listener 8192),
on purpose: what is written there can't be undone. An application that needs
it, or stock's other listeners, should get an error.

## Testing

**Not tried on the tablet yet.** It takes a kernel with the driver. Nothing
of it runs at boot, and a restart undoes it.

```bash
adb root
adb shell modprobe -a -d /vendor/lib/modules qseecomtee
adb shell ls -l /dev/tee0 /dev/teepriv0
adb shell start qsee_supplicant
adb shell "dmesg | grep qsee"
```

The supplicant logs `event=listener_registered` for each of the two
listeners. Then list the applications, and load one, for example Widevine's
if it is among them (`<name>` without `.mdt`):

```bash
adb shell "ls /vendor/firmware_mnt/image/*.mdt"
adb shell qsee-app-loader qcom/sm8150/samsung/gts6lwifi/<name>
```

`event=application_loaded` is the answer hoped for (`application_attached`:
it was already loaded, by the bootloader for instance). Ctrl-C unloads it.
The remote processors' firmware is in the same directory (`adsp`, `cdsp`,
`slpi`, `modem`, `venus`, `a640_zap`): those aren't applications.

The unit tests run on the build machine, from this directory:

```bash
c="src/fs.c src/gpfs.c src/handle_db.c src/path.c src/services.c"
cc -D_GNU_SOURCE -Iinclude -pthread -o /tmp/test-protocol tests/test_protocol.c $c && /tmp/test-protocol
cc -D_GNU_SOURCE -Iinclude -o /tmp/test-app-acquire tests/test_app_acquire.c src/app_acquire.c && /tmp/test-app-acquire
cc -D_GNU_SOURCE -Iinclude -o /tmp/test-notify tests/test_notify.c src/notify.c && /tmp/test-notify
```

## Updating

Copy `LICENSE`, `LICENSES/`, `include/`, `src/` and `tests/` from a new
commit, and bring the source lists in `Android.bp` in line with its Makefile.
Keep the change above, unless upstream has its own.
