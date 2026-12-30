# Video codecs

Codec2's V4L2 components (external/v4l2_codec2) as the AIDL component store,
with stock's codec limits, ahead of the software codecs; the store lets the
CPU read the encoders' input, which they convert from RGB for screen
recordings. The decoders don't know the allocator that a surface's buffers
come from with an AIDL service, and stopped there: the service now presents
the buffers as BufferQueue's, which they do know. H.264, HEVC, VP8 and VP9
play, with seeking, also the first one after a restart. 10-bit HEVC and VP9 are decoded to P010
and keep their HDR10 metadata, for the composer's and the GPU's tone mapping
(to be tested; needs the patches to v4l2_codec2, minigbm and Mesa, and the
kernel's HEVC controls).
The encoders are H.264, VP8 and HEVC, the last with 10 bits per sample for HDR10
and HLG, too, which stock doesn't have. The streams say which colours they
have, and an app's bounds for the quantization and intra refresh reach the
driver (to be tested; needs the patches and the kernel's encoder controls).
MPEG-2 hung Venus after about two seconds, so Android's software decoder takes
it (to be tested); Venus's is left for tests. Apps can ask the hardware decoders
for a low latency (to be tested).
Of the decoder's VTS tests, 48 failed for one reason: the driver refuses input
buffers that are smaller than the format's size, which VTS uses. Their data is
now copied to larger ones (to be tested).
The decoder's compressed pictures (UBWC) can go to the GPU and the display as
they are, instead of a linear copy: off, to be tried with
persist.vendor.gts6lwifi.video_ubwc at 1 and a restart (needs the kernel's
change for it). A video that then changes to a surface that needs linear
pictures stops with an error.

See also: the kernel tree's bringup-notes/video-codecs.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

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

- 2026-12-08 `b2f8ec6` **media: The hardware video codecs, over Venus**
  The kernel now has SM8150's video encoder and decoder (Venus). Serve them to
  Android as Codec2 components: v4l2_codec2's V4L2 components, with their
  store served as the AIDL IComponentStore "default" (their own service is
  HIDL, which the framework no longer takes from a device at this one's
  level); media_codecs_c2.xml with the H.264, HEVC, VP8 and VP9 decoders and
  H.264 and VP8 encoders Venus has on SM8150, with stock's limits and
  performance points; the V4L2 allocators in Codec2's pool mask; Venus's
  modules, loaded with the others that load firmware from /vendor, and
  /dev/video* for the codec service.

- 2026-12-08 `3be0652` **sepolicy: Drop the rules for the codec service that AOSP's policy has**
  AOSP's mediacodec domain already serves hal_codec2 and may open the video
  devices (video_device: chr_file rw_file_perms, dir search).

- 2026-12-08 `9141fc0` **media: List only the codecs a V4L2 device can run**
  With no Venus device in the kernel, the V4L2 store listed all its components
  anyway, and the framework, ranking them first, picked c2.v4l2.avc.decoder,
  which failed to start, and didn't fall back: no video played at all, though
  the software decoders were there. Wrap the store in one that lists only the
  components whose coded format a V4L2 memory-to-memory device takes
  (decoders) or gives (encoders), looked for where and when v4l2_codec2 looks
  (/dev/video0 to 9, once). With no device, the service serves an empty store,
  and the software codecs play.

- 2026-12-14 `a75890d` **media: Rank the hardware encoders after the software ones**
  The V4L2 encoders convert RGB input on the CPU, as SurfaceFlinger gives it
  for a screen recording, but ask Android for input buffers with no CPU
  access: minigbm then refuses to lock them, the encoder fails, and
  screenrecord leaves an empty file, where the software encoders worked. Until
  the encoders ask for what they use, rank them after AOSP's software encoders
  (rank 0x200), which then take screen and camera recordings. Apps can still
  ask for them by name.

- 2026-12-15 `21f3159` **media: Load the camera subsystem after the video codec**
  With the cameras built into the kernel, the camera subsystem took
  /dev/video0 to 15 and the video codec (Venus) got /dev/video16 and 17.
  v4l2_codec2 only looks for its devices among /dev/video0 to 9, so no
  hardware codec was listed and every video played on the software decoders.
  The kernel now builds the camera subsystem as a module: load it after Venus.

- 2026-12-15 `d90b5b1` **Comments give reasons, not the history that found them**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice, without the history of
  how it was found. Comments only.

- 2026-12-20 `b0681fc` **media: Let the CPU read the hardware encoders' input**
  The V4L2 encoders convert RGB input, as SurfaceFlinger gives a screen
  recording, to NV12 on the CPU, but report an input usage for the video
  encoder alone: minigbm then refuses to map the buffers, and screen
  recordings came out empty. The store now adds CPU reads to the input usage
  the encoders' interfaces report.

- 2026-12-20 `047a9ab` **media: The hardware encoders first again**
  The encoders ranked after the software ones because they couldn't map screen
  recordings' input; the store now lets them. Rank them by default, first, as
  the decoders.

- 2026-12-22 `7703aa2` **media: Ask for CPU reads, not protected memory, for the encoders**
  The usage added to the encoders' input was gralloc's value, which Codec2
  reads as protected memory: SurfaceFlinger got no buffer for a recording.

- 2026-12-22 `77db85c` **media: Let the decoders take the surface's buffers**
  The decoders tell the picture buffers apart by the pool's allocator, and
  didn't know the one that AIDL services get a surface's buffers from: playback
  stopped at the first. The service wraps the pool, without a patch to AOSP.

- 2026-12-24 `9ce019b` **README: Format the sources as AOSP does**
  The lines that had grown past 100 columns, and some alignment. Only white
  space changes.

- 2026-12-25 `f7fa8b8` **sepolicy: Only what this tablet needs of db845c's policy, and what QPR2 needs**
  db845c's policy had come as a whole, with domains of tools that aren't here
  and permissions that this tablet has no use for. What Android 17 QPR2 needs
  is added: minigbm's new options, the disk's discard limit whatever the
  disk's name, servicemanager's calls back to the HALs that wait for another
  one, and KeyMint's look at the serial number.

- 2026-12-25 `d5f58ce` **boot: Launch level 37, as the vendor partition is Android 17's own**
  With the level of the stock software (Android 9), Android 17 treated the
  vendor partition as an old one: HIDL's service managers came back, the build
  left out checks, and Android turned off 10-bit video formats and stable
  identities for monitors. The vendor partition is Android 17's own, so say
  so. wificond is gone with it: the framework scans for Wi-Fi networks itself.
  A microSD card adopted before has to be formatted again: adopted storage is
  encrypted with dm-default-key now, not dm-crypt. /data's encryption is the
  same.

- 2026-12-25 `64a9f22` **media: Convert screen recordings from cached memory**
  The recording's frames came to the CPU through memory that it reads slowly,
  by minigbm's choice for all buffers. A patch to minigbm. 9 frames per second
  became 60 at 2560x1600. The firmware lists what its encoder takes: NV12,
  NV21 and P010, and NV12 and 10-bit in Qualcomm's compressed layout. No RGB,
  which Qualcomm's driver dropped with SM8150 as well.

- 2026-12-25 `1ad0af4` **media: Ask for a video frame's display time only when it's due**
  The media server used 5 to 11 % more of a core for a video since Android 17
  QPR2. This looked like the reason, but wasn't. Taken back below.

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

- 2026-12-26 `d8a9b7c` **media: Link the GPU converter with libGLESv3**
  The test's build, too.

- 2026-12-26 `2e2494c` **media: Allow for the texture filter's precision in the test**
  No real picture has such pixels next to each other, and four single reads
  instead of a filtered one would cost the GPU time.

- 2026-12-26 `7cdc112` **sepolicy: Let the video codecs' service look up EGL's driver**
  The conversion works without: persist.graphics.egl only says so when another
  driver than ro.hardware.egl's is chosen.

- 2026-12-26 `5ec3e90` **sepolicy: Quieten all of the video codecs' lookup of a missing property**
  One message each per start.

- 2026-12-27 `96e12ae` **media: Leave a camera's pictures as they are**
  Video from the camera HAL was about to go through the GPU for nothing, and
  wrongly. To be tested on the tablet, as the three below.

- 2026-12-27 `bae3c28` **media: Convert to BT.709 above standard definition**
  The test checks both, by size.

- 2026-12-27 `d5d668e` **media: Only offer the sizes the decoders take**
  Stock's 8K decoding would need v4l2_codec2 and the driver to take it: no use on
  a screen of 2560x1600.

- 2026-12-27 `293bde8` **patches: v4l2_codec2: Tell the driver the decoder's frame rate**
  Some apps ask for thousands of frames per second, to be done as soon as
  possible: only rates of up to 480 count. The setting was tried in a host build
  of v4l2_codec2's interface, the rest only read.

- 2026-12-27 `bfffd94` **patches: v4l2_codec2: Ask the driver for HEVC's levels, not VP9's**
  Found by reading what the framework does with the levels. To be tested on
  the tablet, as the two below.

- 2026-12-27 `f90d2e1` **patches: v4l2_codec2: Decode 10-bit HEVC and VP9 to P010**
  An app that asks for YCBCR_420_888 still gets 8 bits. The settings and the
  reading of the SEI messages were tried in a host build, also with cut off and
  random data, and the rest checked by the compiler against stubs of Android's
  headers.

- 2026-12-27 `f51a6e9` **patches: minigbm: Let the display scan out P010**
  The GPU's import doesn't depend on it, the display's does.

- 2026-12-28 `38bfdbf` **media: Give the encoder the colours that the stream claims**
  A screen recording said that it had sRGB's full range, and had video's limited
  one. The test checks the matrices, ranges and depths, and passes on a PC with
  Mesa's software renderer. To be tested on the tablet, as the six below.

- 2026-12-28 `cb0fcf2` **media: Don't leave ten bits per sample to the CPU**
  It would read them as something else.

- 2026-12-28 `96c8756` **patches: Let the video encoder take P010**
  A patch to minigbm, on top of the one for the display.

- 2026-12-28 `7f9ad92` **patches: Give the video encoder buffers of the size that it asks for**
  For 640x480 or 352x288, for instance.

- 2026-12-28 `fdeb561` **patches: Pass an app's settings on to the video encoder**
  The settings were tried in a host build of v4l2_codec2's interface.

- 2026-12-28 `ec7a0f4` **media: Add the HEVC encoder**
  Camera recordings stay H.264 until recording with the Camera app works.

- 2026-12-28 `c3c5f00` **media: Encode HEVC with ten bits per sample**
  V4L2 has no number for HLG, so v4l2_codec2 writes it into the stream's
  header. Tried on a PC with streams of x265's: FFmpeg reads HLG from them, and
  the pictures are the same as before.

- 2026-12-28 `004b69b` **media: Add the MPEG-2 decoder**
  To be tested on the tablet, as the one below, with interlaced video as well.

- 2026-12-28 `ee83e8d` **media: Decode with a low latency for apps that ask for it**
  Which videos reorder frames was tried on a PC, with streams of x264's and
  x265's and with random changes to them.

- 2026-12-28 `4c223f2` **media: Let videos keep the decoder's compressed pictures**
  Off by default. The patches apply and their syntax was checked; to be tried on
  the tablet, as should 10-bit videos in apps that take 8 bits.

- 2026-12-30 `0cfb1dc` **media: Decode MPEG-2 in software**
  The software decoder takes up to 1920x1088, as the hardware one's entry did.

- 2026-12-30 `adab684` **patches: Take small input buffers in the video decoders**
  The patch applies and its syntax was checked. For VTS, and for apps that hand
  the decoder their own small buffers.
