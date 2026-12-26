# Cameras

Stock's ISP tuning, decoded for libcamera's software ISP (camera/). There is
no camera HAL yet.

See also: the kernel tree's bringup-notes/cameras.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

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
  v4l2_codec2 only looks for its devices among /dev/video0 to 9, so no
  hardware codec was listed and every video played on the software decoders.
  The kernel now builds the camera subsystem as a module: load it after Venus.

- 2026-12-21 `c5fb33a` **camera: Upstream libcamera, with its software ISP, and its cam tool**
  AOSP's libcamera is ChromeOS's, without the software ISP. Build upstream's
  v0.8.0 from a checkout of its own, with the simple pipeline, the software
  ISP on the CPU, stock's decoded tuning, and helpers for the three sensors
  (camera/libcamera). There is no camera HAL yet.

- 2026-12-24 `2a1f160` **camera: Tidy the scripts that decode stock's tuning**
  Unused functions are gone. The tuning files they make are the same, byte for
  byte.

- 2026-12-26 `e5e9dda` **camera: Autofocus in libcamera's software ISP**
  Neither the software ISP nor the simple pipeline handler drove a focus
  lens. A patch to libcamera (patches/external/libcamera-upstream) has them
  find the lens position with the most contrast in the middle of the picture,
  once or whenever the scene changes. Tested with simulated pictures only.

- 2026-12-26 `a2ab3fc` **camera: Focus the rear camera**
  The S5K3M5's tuning file turns the autofocus on, from stock's starting
  position. The kernel tree has the lens' driver.
