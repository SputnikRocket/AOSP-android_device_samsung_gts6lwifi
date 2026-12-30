# GPU

Mesa (freedreno and turnip) built from upstream, with the GPU's firmware;
graphics through minigbm.

See also: the kernel tree's bringup-notes/gpu.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-25 `e277cd4` **Carry the reused sepolicy, without Treble labeling violations**
  The build now stops at the SELinux Treble labeling check, enforced from
  board API level 202604: dragonboard's policy makes tinymix a coredomain and
  labels /system/bin/tinymix, and minigbm_msm's labels the system libdrm.so,
  none of which vendor policy may do. Copy both directories here without those
  (tinymix is db845c's audio mixer setup, which this device does not use;
  dragonboard's policy labels the vendor libdrm.so already) and build with the
  copies.

- 2026-11-26 `637034e` **Install the libraries the Mesa prebuilts link against**
  SurfaceFlinger aborted at every start: libEGL_mesa needs libhardware.so and
  libui.so on the vendor partition, and nothing else on this device's vendor
  partition pulled those in, so the sphal namespace could not load it: dlopen
  failed: library "libhardware.so" not found: needed by
  /vendor/lib64/egl/libEGL_mesa.so in namespace sphal

- 2026-12-07 `531a2f7` **graphics: Build upstream Mesa: OpenGL ES 3.2 and Vulkan 1.3**
  Mesa came from the Linaro vendor package's prebuilts. Build upstream's main
  branch instead, with Mesa's own meson build for Android
  (BOARD_MESA3D_USES_MESON_BUILD): freedreno for OpenGL ES, turnip for Vulkan.
  AOSP's external/mesa3d is Mesa 20.3, so the local manifest puts upstream's
  in its place, pinned to a commit of main. The build machine needs meson 1.7
  or later, mako, flex, bison and glslangValidator. TARGET_BUILD_MESA=false
  takes the prebuilts, as before.

- 2026-12-07 `676f08b` **graphics: Take upstream Mesa from vendor/mesa3d**
  The build stopped at Mesa: the build refuses Android.mk files under
  external/ (only an allowlist of AOSP's own may be there), and Mesa's Android
  build is its Android.mk. Replacing AOSP's external/mesa3d also took away the
  Soong modules gfxstream and goldfish build from it. Put upstream Mesa in
  vendor/mesa3d instead, next to AOSP's external/mesa3d, which builds no
  driver for this device.

- 2026-12-07 `0014ed5` **sepolicy: Mesa's flags library, the codecs' minigbm option, the backlight class, quotas**
  Upstream Mesa's drivers load libaconfig_storage_read_api_cc from the vendor
  partition into SurfaceFlinger, apps and the boot animation: label it a same-
  process HAL library, as the drivers are; the media codecs map graphics
  buffers through minigbm, which reads its option (vendor.minigbm.debug): let
  mediaswcodec and mediaserver read it; the composer finds the panel's
  backlight through /sys/class/backlight, whose entries are links: label the
  class directory and let it read them; system_suspend reads the keys' wakeup
  source; installd asks every mounted filesystem for its quotas: not the read-
  only firmware, persist and EFS partitions, which have none.

- 2026-12-24 `318a7fb` **graphics: Leave out AOSP's turnip, which has ours' name**
  Android 17 QPR2 has a new Mesa, with a Vulkan driver of the same name as
  ours. The local manifest makes the build skip it.

- 2026-12-25 `03e1d22` **display: Blur the background of windows that ask for it**
  The notification shade, the power menu and others; the GPU draws it.

- 2026-12-25 `facc73d` **sepolicy: Three libraries and a directory that are needed after all**
  Labels that the cleanup of db845c's policy had taken out: apps couldn't have
  loaded Mesa with SELinux enforcing.

- 2026-12-25 `62e46ef` **graphics: Leave the composition to the display controller again**
  The GPU drew nearly every frame since Android 17 QPR2, which looked right,
  but costs power. A patch to AOSP, upstream's own.

- 2026-12-25 `64a9f22` **media: Convert screen recordings from cached memory**
  The recording's frames came to the CPU through memory that it reads slowly,
  by minigbm's choice for all buffers. A patch to minigbm.

- 2026-12-25 `b0420e9` **graphics: Draw the interface with Vulkan**
  The display controller can flip and turn a picture by 180 degrees, but not
  by 90, and the panel is a landscape one. Apps in portrait now take no GPU
  composition, and there were no GPU faults. The home screen in portrait still
  does: its wallpaper is the one layer that has to be rotated.

- 2026-12-25 `617d06d` **graphics, media: Room for all of Mesa's functions, not for frame times**
  With OpenGL ES, the interface's own renderer came first in each process, and
  had most likely asked for the functions that the app lacks now. What the
  media server spends its time on is system calls: each frame's buffer is
  imported anew, by AOSP's design.

- 2026-12-25 `680d043` **media: Convert screen recordings on the GPU**
  Android waits for a picture to be finished before it queues it, and the
  encoder's driver doesn't wait for the GPU, so the thread does. Three NV12
  pictures are enough: v4l2_codec2 has two at the driver. An app's or
  SurfaceFlinger's buffers are imported once each, and told apart by their
  dma-buf's inode number. The conversion has a test, which compares each value
  with the formula.

- 2026-12-26 `7cdc112` **sepolicy: Let the video codecs' service look up EGL's driver**
  The conversion works without: persist.graphics.egl only says so when another
  driver than ro.hardware.egl's is chosen.

- 2026-12-26 `5ec3e90` **sepolicy: Quieten all of the video codecs' lookup of a missing property**
  One message each per start.

- 2026-12-27 `e92f23e` **patches: mesa3d: Let turnip sample P010**
  Linear pictures only, as the video codec gives them. To be tested on the
  tablet.

- 2026-12-30 `fcc73b6` **media: Let the GPU conversion's test take the texture filter's precision**
  The pictures were right: the largest differences were 1.39 steps of 8 bits and
  3.62 of 10, in noise.

- 2026-12-30 `a933b5c` **sepolicy: Let the media server read Mesa's options**
  Denied on build 181, when it took a picture from an HDR video for its
  thumbnail. Not run on the tablet yet.
