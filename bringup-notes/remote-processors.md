# Remote processors

rmtfs (read-only), tqftpserv and the protection domain mapper serve the modem
and the DSPs, with their firmware from the stock partitions.

See also: the kernel tree's bringup-notes/remote-processors.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-11-26 `610a06b` **Start the remote processors other than the modem, by name**
  init started all four remote processors once their firmware partition was
  mounted, by number. The modem, which also runs the WLAN firmware, needs
  rmtfs from its first moments, and rmtfs starts it itself (-s) once it serves
  the modem's file system: started earlier, before rmtfs and tqftpserv run, it
  would come up without them. The numbers also follow probe order. Start them
  from a script instead, by name, all but the modem.

- 2026-11-26 `dde84fe` **Install the modem's firmware next to the WLAN firmware**
  The modem, which runs the WCN3998's WLAN firmware, never started: its
  firmware isn't on the firmware partition (apnhlos) the other remote
  processors load from, but on its own modem partition. It fetches the WLAN
  firmware, wlanmdsp.mbn, over QRTR from tqftpserv, which looks for it next to
  the modem's own firmware only, and Samsung's is on neither partition but on
  the stock vendor one: the two have to share a directory.

- 2026-11-27 `8527e48` **Label the remote processors' wakeup sources, let set_bdaddr stat cmdline**
  system_suspend reads the names of all wakeup sources, and those of the
  remote processors were labeled sysfs_remoteproc with the rest of their
  devices; label them sysfs_wakeup as db845c does. set_bdaddr.sh greps the
  serial number from /proc/cmdline, and grep stats the file before reading it,
  which db845c's policy doesn't allow.

- 2026-11-30 `9e367e6` **Load the remote processors' loader from /vendor**
  The kernel's remote processor loader (qcom_q6v5_pas) was built in, so it
  probed, and tried to start the ADSP, CDSP and SLPI, long before their
  firmware was mounted, and a script started them again from init once it was.
  It is a module now: load it with the Wi-Fi and Bluetooth modules, once
  /vendor and the firmware partition are mounted, and it starts them itself.
  Drop the script, its service and its SELinux domain.

- 2026-12-01 `40886d6` **Serve the modem with upstream tqftpserv, and log what it asks for**
  At many boots the modem restarted every 40 s, up to ten times, with no
  reason given, and the WLAN firmware (which it runs, and loads over TFTP)
  only came up after the last restart.

- 2026-12-01 `758f981` **Wi-Fi and modem: Wait longer for the WLAN firmware, log rmtfs's requests**
  In X2, the modem restarted once at boot, 40 s after it started, and wlan0
  appeared 3.8 s after the Wi-Fi HAL had given up waiting (three times 10 s);
  Wi-Fi then stayed off until turned off and on. Wait 20 s each time: about a
  minute in all.

- 2026-12-01 `663020d` **Fix the build, and replace the made-up HALs: health, thermal, power stats**
  X2's build failed twice: The audio APEX couldn't list AOSP's effect
  libraries, which are only visible to AOSP's own audio APEX. Keep AOSP's APEX
  whole (its effects, their service, Bluetooth audio, the VINTF declarations),
  and install this device's core service in /vendor instead, under the same
  init service name: init reads /vendor/etc/init before the APEXes' scripts
  and ignores their later definition, so it runs in place of the APEX's.;
  tqftpserv's decompression stubs (built without liblzma and libzstd) leave a
  parameter unused.
