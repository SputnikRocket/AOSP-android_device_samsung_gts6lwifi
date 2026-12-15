# Cameras

Stock's ISP tuning, decoded for libcamera's software ISP (camera/). There is
no camera HAL yet.

See also: the kernel tree's bringup-notes/cameras.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-12-14 `9ab775f` **camera: Stock's ISP tuning, decoded, for libcamera's software ISP**
  Decode stock's CamX Chromatix tuning (com.samsung.tuned.lsi_s5k3m5.bin for
  the rear camera, and Qualcomm's default, which stock uses for the front and
  ultra wide ones) into libcamera software ISP tuning files: the black level,
  the AWB reference points as a Bayesian AWB curve, the colour correction
  matrices by colour temperature, and the lens shading tables, resampled to
  the software ISP's grid. Add the tools that read the stock files and write
  these, and notes on the format and on what the software ISP can't take (the
  gamma table, noise reduction, sharpening, low light sets).

- 2026-12-14 `98a3371` **camera: Ignore the tools' Python bytecode**

- 2026-12-15 `21f3159` **media: Load the camera subsystem after the video codec**
  With the cameras built into the kernel, the camera subsystem took
  /dev/video0 to 15 and the video codec (Venus) got /dev/video16 and 17.
  v4l2_codec2 only looks for its devices among /dev/video0 to 9, so in X12 no
  hardware codec was listed and every video played on the software decoders.
  The kernel builds the camera subsystem as a module from CI run 107: load it
  after Venus. The README's module list gets Venus's modules too, which it
  lacked.
