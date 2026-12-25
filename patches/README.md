# Patches to AOSP and Mesa

What this tablet needs and can't have from the device tree. After each
`repo sync`, from the top of the AOSP tree:

```bash
device/samsung/gts6lwifi/patches/apply.sh
```

The build stops, and says so, if they are missing ([`Android.mk`](../Android.mk)).

| Patch | Why |
| --- | --- |
| [`compare-color-gamuts.patch`](external/drm_hwcomposer/compare-color-gamuts.patch) | Upstream drm_hwcomposer's own fix, from after Android 17 QPR2. The composer has the GPU draw the whole screen when its windows have different colour spaces, and took a window that names none, as the status bar, for different from sRGB: the GPU drew every screen with a status bar |
| [`msm-cached-memory.patch`](external/minigbm/msm-cached-memory.patch) | minigbm made all buffers write-combined, which the CPU reads many times slower than its caches. The video encoder's service converts a screen recording's RGB with the CPU: a whole core for 9 frames per second at 2560x1600 |
| [`egl-function-slots.patch`](frameworks/native/egl-function-slots.patch) | libEGL gives each process 256 functions that it doesn't know itself, and Mesa has all of desktop OpenGL's, too. Apps that ask for every function they know of ran out, and closed |
| [`netd-bpf-linux-7.3.patch`](packages/modules/Connectivity/netd-bpf-linux-7.3.patch) | Android 17 QPR2 supports kernels up to 6.18, Android 18 also 7.3, which this tablet has. Three of the BPF programs that count and filter the network's traffic exist for 7.3 from Android 18 on only, and without them the tablet restarts at each boot. The four programs that Android has for TCP's congestion feedback (AccECN, for L4S) don't exist for 7.3 at all, not even in Android 18: 7.3 has its own |
| [`tu-address-alignment.patch`](vendor/mesa3d/tu-address-alignment.patch) | The colour cache of the Adreno 640 reads from the start of the 64 KiB block that a surface's address is in, and faults if nothing is there. The kernel aligns the buffers of Mesa's OpenGL ES driver, but the Vulkan driver picks its addresses itself |
