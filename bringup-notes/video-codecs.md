# Video codecs

Codec2's V4L2 components (external/v4l2_codec2) as the AIDL component store,
with stock's codec limits; the hardware encoders rank after the software ones,
as they can't take screen recordings.

See also: the kernel tree's bringup-notes/video-codecs.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-12-07 `0014ed5` **sepolicy: X8's denials**
  * Upstream Mesa's drivers load libaconfig_storage_read_api_cc from the
  vendor partition into SurfaceFlinger, apps and the boot animation: label it
  a same-process HAL library, as the drivers are; The media codecs map
  graphics buffers through minigbm, which reads its option
  (vendor.minigbm.debug): let mediaswcodec and mediaserver read it, as
  minigbm's policy lets the other graphics clients; The composer finds the
  panel's backlight through /sys/class/backlight, whose entries are links:
  label the class directory and let it read them; system_suspend reads the
  keys' wakeup source; installd asks every mounted filesystem for its quotas:
  not the read-only firmware, persist and EFS partitions, which ...

- 2026-12-08 `b2f8ec6` **media: The hardware video codecs, over Venus**
  Kernel run 84 adds SM8150's video encoder and decoder (Venus) to the
  mainline kernel. Serve them to Android as Codec2 components: v4l2_codec2's
  V4L2 components (external/v4l2_codec2, in AOSP's manifest), whose own
  service is HIDL, which the framework no longer takes from a device at this
  one's compatibility level (202504): serve their component store as the AIDL
  IComponentStore "default" instead, as AOSP's sample service does, with its
  seccomp policy and the system calls libchrome's message loops make on top of
  it;; media_codecs_c2.xml: the H.264, HEVC, VP8 and VP9 decoders and H.264
  and VP8 encoders Venus has on SM8150, with stock's limits and performance
  points (its OMX.qcom.video.* ...

- 2026-12-08 `3be0652` **sepolicy: Drop the rules for the codec service that AOSP's policy has**
  AOSP's mediacodec domain already serves hal_codec2 and may open the video
  devices (video_device: chr_file rw_file_perms, dir search).

- 2026-12-08 `9141fc0` **media: List only the codecs a V4L2 device can run**
  In X9 the kernel had no Venus device, but the V4L2 store listed all its
  components anyway, and the framework, ranking them first, picked
  c2.v4l2.avc.decoder, which failed to start ("No devices supporting H264"),
  and didn't fall back: no video played at all, though the software decoders
  were there. Stopping the service made clients wait for it instead.

- 2026-12-14 `a75890d` **media: Rank the hardware encoders after the software ones**
  The V4L2 encoders convert RGB input on the CPU, as SurfaceFlinger gives it
  for a screen recording, but ask Android for input buffers with no CPU
  access: minigbm then refuses to lock them, the encoder fails, and
  screenrecord leaves an empty file (X10; X9's recording, in software,
  worked). Until the encoders ask for what they use, rank them after AOSP's
  software encoders (rank 0x200), which then take screen and camera
  recordings. Apps can still ask for them by name.

- 2026-12-15 `21f3159` **media: Load the camera subsystem after the video codec**
  With the cameras built into the kernel, the camera subsystem took
  /dev/video0 to 15 and the video codec (Venus) got /dev/video16 and 17.
  v4l2_codec2 only looks for its devices among /dev/video0 to 9, so in X12 no
  hardware codec was listed and every video played on the software decoders.
  The kernel builds the camera subsystem as a module from CI run 107: load it
  after Venus. The README's module list gets Venus's modules too, which it
  lacked.

- 2026-12-15 `d90b5b1` **Drop test-round and kernel-run references from comments**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice. They no longer cite the
  test rounds or kernel CI runs that found it.
