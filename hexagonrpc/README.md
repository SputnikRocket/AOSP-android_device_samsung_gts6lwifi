# hexagonrpc

hexagonrpcd serves the SLPI (the sensor DSP) its files over FastRPC: the
sensors' configuration and registry. It is linux-msm's
[hexagonrpc](https://github.com/linux-msm/hexagonrpc), at commit
`da7a3742ab8d5273a281b70ee11f16fb2cb6a690`: the library (`libhexagonrpc/`,
`include/`) and the daemon (`hexagonrpcd/`), unchanged, under its license
(`COPYING`, GPL-3.0-or-later).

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
