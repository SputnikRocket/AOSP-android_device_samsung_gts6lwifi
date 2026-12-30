# Cameras

A camera HAL of our own (camera/hal) over upstream libcamera, whose software
ISP runs on the GPU with stock's ISP tuning, decoded (camera/). It passes
Android's tests with simulated cameras. On the tablet, all three cameras give
pictures. Video recording waits for the video encoder.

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

- 2026-12-26 `1b5b12b` **camera: Let setup.sh patch libcamera**
  What the cameras need from libcamera itself are patches in
  patches/external/libcamera-upstream, which setup.sh applies.

- 2026-12-26 `d119b8a` **camera: Process the images on the GPU**
  The software ISP turned the raw frames into images on the CPU, which can't
  keep up with 13 megapixels at 30 frames per second. Build its OpenGL ES
  implementation, patched for Android's EGL, for this tablet's strides, which
  the GPU can't import (without a copy of each frame), and to use all 10 bits
  of the pixels. Checked against a reference with a software renderer.

- 2026-12-26 `7b45d83` **camera: Expose longer in the dark, and without flicker**
  Patches to libcamera: frames can take longer in the dark
  (FrameDurationLimits), and the exposure can avoid the flicker of lamps on
  50 and 60 Hz mains.

- 2026-12-26 `b20b1d6` **camera: Keep the white balance when it is locked**
  A patch to libcamera: turning its algorithm off put the colour gains back
  to 1.

- 2026-12-26 `a861867` **camera: Add a camera HAL over libcamera**
  An AIDL provider (V4) for the three cameras (camera/hal). The GPU makes all
  of a request's pictures of the software ISP's one frame, straight into
  their buffers, with noise reduction and sharpening, and photos are
  compressed on a thread of their own. Android's VTS passes on a PC, with
  simulated cameras. Not tested on the tablet yet.

- 2026-12-26 `4c71cf5` **camera: Build the camera HAL, and let it use the cameras**
  With its features, SELinux policy, device nodes, and the profiles that
  videos are recorded with, up to 1080p.

- 2026-12-27 `6bcac9a` **overlay: Offer the microphone and camera switches**
  Android's privacy switches, which cut every app off from the microphones or
  the cameras, are off unless the device says it supports them. The framework
  does the work: no driver or HAL is involved.

- 2026-12-27 `5ff7b05` **sepolicy: Let the camera HAL find the GPU**
  With SELinux enforcing, the HAL couldn't have listed /dev/dri, where Mesa
  looks for the GPU, and would have had no pictures. Found by checking what it
  opens against the compiled policy.

- 2026-12-27 `5f7a8a5` **camera: Keep each frame long enough for its exposure**
  Only the frames with new statistics, every fourth, were long enough for a
  long exposure, so in the dark the others would have been cut to 1/30 s.
  Checked with exposures of up to 9000 lines.

- 2026-12-27 `b81e720` **camera: Complete the frames that the GPU couldn't process**
  libcamera kept their buffers, and the HAL gave the camera up after five
  seconds. Now only the frame is lost.

- 2026-12-27 `b89224e` **camera: Leave the buffers alone that aren't free yet**
  The HAL wrote into buffers whose fence took more than a second, and didn't
  give back the fences that it hadn't waited for.

- 2026-12-27 `1f37e5f` **camera: Report no focus once an app cancelled it**
  In the automatic mode, a cancelled focus still read as locked.

- 2026-12-27 `68e7339` **camera: Stop the camera while no requests come**
  An open camera that nobody takes pictures with stops after three seconds.
  Tested on a PC with simulated cameras, with the locks held over the pause;
  how long the sensors take to start again is for the tablet to show.

- 2026-12-27 `514017d` **camera: Tell libcamera the sensors' delays**
  From stock's sensor data. Built, with libcamera's tests; not run on the
  tablet yet.

- 2026-12-27 `9afebbf` **camera: Search for the focus where stock does**
  From stock's autofocus tuning. Tested with simulated contrast curves only.

- 2026-12-27 `f385656` **camera: Wait for a dropped session to let go of the camera**
  From the VTS results of build 163. Tested on a PC with simulated cameras:
  a new test failed in all 20 rounds without it, and passes with it.

- 2026-12-27 `080e022` **sepolicy: Let the camera service map graphics buffers**
  Seen on the tablet, with the policy permissive: cameraserver may not look
  into /dev/dri, where minigbm finds the GPU. Enforced, the camera app takes no
  photo, as build 163 confirmed. The rule itself hasn't run on the tablet yet.

- 2026-12-28 `093f555` **camera: Focus and expose for regions, and use the modules' calibration**
  Libcamera's part. Tested with a simulated lens and this tablet's calibration
  data on a PC only.

- 2026-12-28 `1d6892a` **camera: Tune for the factory calibration**
  The references are decoded from stock's libraries. The colours are to be looked
  at on the tablet.

- 2026-12-28 `41c376c` **camera: Hold the colours with the white balance, report each frame's values**
  Locking the white balance no longer changes the colours. Tested on a PC only.

- 2026-12-28 `905ae18` **camera: hal: Add regions and manual control**
  Tap to focus and to meter, manual exposure, focus distance, white balance,
  colours and tone curves. 73 tests pass on a PC with simulated cameras; not run
  on the tablet yet.

- 2026-12-28 `521ff16` **camera: Prepare libcamera and minigbm for raw streams**
  Needed for raw streams. patches/apply.sh has to run again.

- 2026-12-28 `25e5c1c` **camera: hal: Add raw streams**
  Raw photos, for DNG files. Tested on a PC with simulated cameras only.

- 2026-12-28 `9f62a50` **camera/libcamera: Make the frames with a compute shader**
  A quarter of the instructions of the fragment shader for each pixel, with the
  same pictures on a PC. The time on the tablet is to be measured.

- 2026-12-28 `a6952e6` **camera/hal: Smaller frames for wide streams**
  Without the lines that they don't show, and no more scaling in the software ISP.

- 2026-12-28 `295645c` **camera: Record 4K video**
  3840x2160 at 30 frames per second with the main rear camera, at stock's 48 Mbit/s.

- 2026-12-28 `92fd9d7` **camera/hal: Let pictures show a warped part of the frame**
  Needed for video stabilisation.

- 2026-12-28 `becb0a2` **camera/hal: Stabilise videos with the gyroscope**
  Against turning, line by line, with 85% of the field of view. Tested on a PC
  with a simulated gyroscope only: the directions are to be checked on the tablet.

- 2026-12-29 `452cdbf` **camera/libcamera: Link the library with the compute shaders' functions**
  They are in libGLESv3, so libcamera didn't link in an Android build.

- 2026-12-30 `a41e376` **patches: Camera2: Keep photos that it finds twice**
  It took them for deleted if its search for new photos found them before it
  was done saving them. About one in five was lost in a test.

- 2026-12-30 `2ca2a83` **sepolicy: Let the camera HAL read the front camera's calibration**
  Its EEPROM isn't on the camera subsystem's buses, so SELinux denied it.

- 2026-12-30 `cf88c66` **camera/hal: Give wide frames a height that the GPU driver takes**
  Mesa refused buffers of 1446 lines, so wide streams of the ultra wide camera
  failed, and with them 10 tests of the VTS.

- 2026-12-30 `c143f24` **camera: Faster and finer autofocus**
  A measurement on every frame of a scan, not on every fourth, and the peak
  between the steps, which are finer. In a simulation, 0.5 to 1 second at 30
  frames per second, not 3; and within 1 step of the lens, not 4.

- 2026-12-30 `3708e18` **camera/libcamera: Import raw frames of any size into the GPU**
  Mesa refused those of the ultra wide and the front camera, and the main one's
  largest, so each was copied first.
