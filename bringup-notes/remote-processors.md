# Remote processors

rmtfs (read-only), tqftpserv and the protection domain mapper serve the modem
and the DSPs, with their firmware from the stock partitions.

See also: the kernel tree's bringup-notes/remote-processors.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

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
  The modem could restart once at boot, 40 s after it started, and wlan0 then
  appeared after the Wi-Fi HAL had given up waiting (three times 10 s): Wi-Fi
  stayed off until turned off and on. Wait 20 s each time, about a minute in
  all. rmtfs, which serves the modem its file system, logged nothing during
  the modem's failed starts: run it with -v, which logs each request. Let
  rmtfs and tqftpserv write to the kernel log, and tqftpserv reach the
  firmware partition through its link, which it was denied.

- 2026-12-01 `663020d` **Fix the build, and replace the made-up HALs: health, thermal, power stats**
  Two build failures: the audio APEX couldn't list AOSP's effect libraries,
  which only AOSP's own audio APEX may see, so AOSP's APEX stays whole and
  this device's core service is installed in /vendor under the same init
  service name, which init runs in place of the APEX's; and tqftpserv's
  decompression stubs left a parameter unused. The HALs that reported made-up
  values are replaced: health by AOSP's HAL, which reads the fuel gauge and
  the USB port; thermal by this device's HAL over the kernel's thermal zones
  and cooling devices; and the power statistics HAL, with no rail monitors to
  read, is left out.

- 2026-12-25 `b092f14` **boot: Limit the root services to the capabilities they need**
  rmtfs, tqftpserv and the power HAL ran as root with every capability.

- 2026-12-25 `20b300d` **boot: Print only critical kernel messages behind Android's display**
  The console shows again at shutdown, with messages that Android's services
  had printed as errors, but aren't: a process group's cgroup.kill, or a USB
  driver's place in /sys, that was already gone.

- 2026-12-25 `facc73d` **sepolicy: Three libraries and a directory that are needed after all**
  Labels that the cleanup of db845c's policy had taken out: apps couldn't have
  loaded Mesa with SELinux enforcing.

- 2026-12-27 `4903a1b` **tqftpserv: Fix three memory errors in the firmware lookup**
  An uninitialized path, a write one byte past a buffer and a leak, in the
  lookup of each file that the modem reads.

- 2026-12-27 `03b1ff7` **init: Drop the directories of db845c's tqftpserv**
  Only the old copy of tqftpserv used /data/vendor/readonly and
  /data/vendor/readwrite.
