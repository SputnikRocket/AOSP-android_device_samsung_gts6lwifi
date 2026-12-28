# Patches to AOSP and Mesa

What this tablet needs and can't have from the device tree. After each
`repo sync`, from the top of the AOSP tree:

```bash
device/samsung/gts6lwifi/patches/apply.sh
```

The build stops, and says so, if they are missing ([`Android.mk`](../Android.mk)).

Those in `external/libcamera-upstream` are for libcamera's own checkout:
[`camera/libcamera/setup.sh`](../camera/libcamera/README.md) applies them.

| Patch | Why |
| --- | --- |
| [`compare-color-gamuts.patch`](external/drm_hwcomposer/compare-color-gamuts.patch) | Upstream drm_hwcomposer's own fix, from after Android 17 QPR2. The composer has the GPU draw the whole screen when its windows have different colour spaces, and took a window that names none, as the status bar, for different from sRGB: the GPU drew every screen with a status bar |
| [`readback-only-with-clones.patch`](external/drm_hwcomposer/readback-only-with-clones.patch) | drm_hwcomposer offered to read the screen's picture back whenever the display controller can write to memory. This one can't do that while it also drives the panel, and the kernel refused such frames, which failed a test of the composer's VTS. The composer now asks the kernel if both work together. Android itself doesn't read back |
| [`panel-hdr-and-wide-color.patch`](external/drm_hwcomposer/panel-hdr-and-wide-color.patch) | drm_hwcomposer only shows HDR and wide colour on displays with an EDID and a display controller with a colour pipeline. The panel has no EDID, and the mainline driver no such pipeline, but the panel has a wide gamut and the GPU can tone-map. The composer now takes the panel's colour modes and luminance from properties, switches the panel's mode through its driver, and leaves the layers that need converting to the GPU |
| [`libcamera-visibility.patch`](external/libyaml/libcamera-visibility.patch) | AOSP only lets its own libcamera use libyaml, and Soong stops at the checkout of upstream's |
| [`msm-cached-memory.patch`](external/minigbm/msm-cached-memory.patch) | minigbm made all buffers write-combined, which the CPU reads many times slower than its caches. With them, converting a screen recording's RGB for the video encoder on the CPU took a whole core for 9 frames per second at 2560x1600. The GPU does that now, but the CPU still has to if it can't, and apps read such buffers, too |
| [`msm-p010-scanout.patch`](external/minigbm/msm-p010-scanout.patch) | minigbm only let the display show P010, the format of 10-bit video, on the SC7280. The SM8150's display controller takes it as well, and without this no buffer for such a video can be allocated |
| [`decoder-frame-rate.patch`](external/v4l2_codec2/decoder-frame-rate.patch) | The video decoder's driver sets its clock rate and memory bandwidth by the frame rate, which v4l2_codec2 only gives for the encoder. The driver assumes 30 frames per second otherwise, too little for 3840x2160 at 60 and above, or for fast playback |
| [`decoder-hevc-levels.patch`](external/v4l2_codec2/decoder-hevc-levels.patch) | v4l2_codec2 asked the driver for the levels of VP9 where it meant HEVC, so that Android listed none of the hardware HEVC decoder's profiles. It also lists the High tier now, which many 4K videos have |
| [`decoder-high-bit-depth.patch`](external/v4l2_codec2/decoder-high-bit-depth.patch) | v4l2_codec2 only has pictures with 8 bits per sample. HEVC Main 10 and VP9 profile 2 are now decoded to P010, with 10, and the HDR10 metadata in HEVC streams is passed on |
| [`audio-processing-visibility.patch`](external/webrtc/audio-processing-visibility.patch) | AOSP only lets its own effects, and products under `vendor/`, use WebRTC's audio processing. This tablet's audio HAL cancels the echo of the speakers in calls with it |
| [`egl-function-slots.patch`](frameworks/native/egl-function-slots.patch) | libEGL gives each process 256 functions that it doesn't know itself, and Mesa has all of desktop OpenGL's, too. Apps that ask for every function they know of ran out, and closed |
| [`aptx-low-latency.patch`](packages/modules/Bluetooth/aptx-low-latency.patch) | Android's Bluetooth stack lacks aptX Low Latency, which some headphones for games and TV have. The encoding is that of aptX, which it has; the patch adds the codec's own identification, its smaller packets and the setting of the headphones' buffer. `atest net_test_stack_a2dp_codecs_native` checks it |
| [`opus-keep-user-choice.patch`](packages/modules/Bluetooth/opus-keep-user-choice.patch) | Android's Bluetooth stack takes Opus for its low latency codec, and turns it off as soon as sound starts that didn't ask for that, also if the user picked it in the developer options |
| [`samsung-scalable-codec.patch`](packages/modules/Bluetooth/samsung-scalable-codec.patch) | Samsung's Galaxy Buds have a codec of Samsung's (SSC, "Scalable"), which Android's Bluetooth stack lacks. The patch adds it, with [a free encoder](https://github.com/WillyBilly06/samsung-ssc-encoder) (BSD-3-Clause) in place of stock's proprietary one. The capabilities, packets and bit rates are those of stock's stack. `atest net_test_stack_a2dp_codecs_native` checks it |
| [`snapdragon-aptx-adaptive.patch`](packages/modules/Bluetooth/snapdragon-aptx-adaptive.patch) | Android's Bluetooth stack lacks aptX Adaptive, which many headphones have. The patch adds its first release (44.1 and 48 kHz, 24 bits, a mode of low latency for games), with an encoder of our own, written from a study of the format and compared to the bit with Qualcomm's (its README has the differences). It comes after the other codecs' patches, whose lines it changes. `atest net_test_stack_a2dp_codecs_native` checks it |
| [`netd-bpf-linux-7.3.patch`](packages/modules/Connectivity/netd-bpf-linux-7.3.patch) | Android 17 QPR2 supports kernels up to 6.18, Android 18 also 7.3, which this tablet has. Three of the BPF programs that count and filter the network's traffic exist for 7.3 from Android 18 on only, and without them the tablet restarts at each boot. The four programs that Android has for TCP's congestion feedback (AccECN, for L4S) don't exist for 7.3 at all, not even in Android 18: 7.3 has its own |
| [`tu-address-alignment.patch`](vendor/mesa3d/tu-address-alignment.patch) | The colour cache of the Adreno 640 reads from the start of the 64 KiB block that a surface's address is in, and faults if nothing is there. The kernel aligns the buffers of Mesa's OpenGL ES driver, but the Vulkan driver picks its addresses itself |
| [`tu-p010.patch`](vendor/mesa3d/tu-p010.patch) | Mesa's Vulkan driver lacks P010, the format of 10-bit video, which the hardware and the OpenGL ES driver have. Android draws apps with Vulkan here, and a 10-bit video in one of their views had no format that it could read |
