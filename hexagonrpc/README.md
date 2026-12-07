# hexagonrpc

hexagonrpcd serves the SLPI (the sensor DSP) its files over FastRPC: the
sensors' configuration and registry. It is linux-msm's
[hexagonrpc](https://github.com/linux-msm/hexagonrpc), at commit
`da7a3742ab8d5273a281b70ee11f16fb2cb6a690`: the library (`libhexagonrpc/`,
`include/`) and the daemon (`hexagonrpcd/`), under its license (`COPYING`,
GPL-3.0-or-later), with these changes to the daemon:

* `listener.c`: a request it can't serve gets its error as the answer, and
  the listener waits for the next one, as Qualcomm's library does, instead
  of exiting. When a client attaches to the sensor PD again, the PD's first
  request has handle -1 (X6: the second start exited at once).
* `rpcd_builder.c`: the tree has the registry's version,
  `/mnt/vendor/persist/sensors/registry/sns_reg_version` (`sensors/sns_reg_version`
  in the `-R` directory), and Samsung's `/sys/class/sensors/ssc_core`
  (`ssc_core/`), both of which Samsung's `sns_reg_config` names. Without the
  version, the SLPI generated the registry again (X6). The `-R` directory's
  `/sys/devices/soc0` is `soc0/` (upstream's `socinfo/`): X6's tree had a
  link there, which a build tree from then still has.
* `apps_std.c`: attempts to open a file for writing, which the daemon
  refuses, are logged 20 times, then no more. The SLPI tried about 1500
  times in a row when it generated its registry again (X7).

Upstream's Android.bp files list sources it renamed or removed long ago
(`context.c`, `fastrpc.c`, `interfaces.c`, `aee_error.c`), so a checkout of
it breaks the whole build. [`Android.bp`](Android.bp) here builds what its
meson.build builds, with the module names prefixed (`gts6lwifi_`) and the
installed names upstream's: `/vendor/bin/hexagonrpcd`,
`/vendor/lib64/libhexagonrpc.so`.

## Updating

Copy `COPYING`, `include/`, `libhexagonrpc/` and `hexagonrpcd/` from a new
commit, without its Android.bp files, and bring the source lists in
`Android.bp` in line with the meson.build files.
Keep the two changes above, unless upstream has its own.
