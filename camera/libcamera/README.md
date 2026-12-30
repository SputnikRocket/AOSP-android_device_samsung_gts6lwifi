# libcamera for the cameras

The camera subsystem (CAMSS) gives raw Bayer frames: the IFEs' own image
pipeline, and the offline ISP, have no mainline driver. Upstream libcamera
turns them into images with its simple pipeline handler and software ISP
(debayering, black level, white balance, colour correction, lens shading,
exposure and gain), tuned with stock's decoded tuning (`../tuning`).

AOSP's `external/libcamera` is ChromeOS's, without the software ISP, so the
device builds upstream's, v0.8.0, from a checkout of its own, with build
files from here, in a Soong namespace of its own.

## Setup

1. Copy [`local_manifest.xml`](local_manifest.xml) to
   `.repo/local_manifests/`, and `repo sync external/libcamera-upstream`.
2. From the top of the tree, after each sync of it:

   ```bash
   device/samsung/gts6lwifi/camera/libcamera/setup.sh
   ```

   It copies [`overlay`](overlay) into the checkout: the `Android.bp` files
   (`Android.bp.in` here, so that Soong doesn't read them in this tree), the
   device's sources, and the files Soong's packaging of libcamera's code
   generators needs. Then it applies the
   [patches](../../patches/external/libcamera-upstream) to upstream's files.

`device.mk` builds libcamera, the software ISP's IPA, the tuning, the camera
HAL ([`../hal`](../hal)) and `cam` (userdebug) only once the checkout has its
`Android.bp`.

## What the build has

As meson would build it with `-Dpipelines=simple -Dipas=simple
-Dsoftisp-gpu=enabled -Dudev=disabled -Dtracing=disabled`:

* `libcamera-base`, `libcamera` (`/vendor/lib64`): the simple pipeline
  handler, which takes `qcom-camss` with the software ISP on the GPU
  (OpenGL ES), or on the CPU if that has no EGL display.
* `ipa_softisp` (`/vendor/lib64/libcamera`): the software ISP's IPA, with
  sensor helpers for the S5K3M5, S5K4HA and S5K5E9
  ([`overlay/gts6lwifi/camera_sensor_helpers.cpp`](overlay/gts6lwifi/camera_sensor_helpers.cpp)):
  analogue gain code over 32, as their drivers take it.
* The tuning, in `/vendor/etc/libcamera/ipa/softisp/<sensor>.yaml`.
* `cam`, libcamera's capture tool.

Device specifics:

* **IPA modules run in the camera's process.** libcamera only does that for
  a module signed at build time with OpenSSL, which Android's build doesn't
  have; it runs any other in a process of its own. The modules here are on
  the vendor partition, which verified boot protects:
  [`overlay/gts6lwifi/ipa_trust.cpp`](overlay/gts6lwifi/ipa_trust.cpp)
  takes the place of the signature check.
* **The code generators** (controls, formats, and the IPC interfaces from
  `.mojom` files) run as Soong host tools. The mojo tools find Jinja's
  precompiled templates from their own path, which is inside a zip in a
  Soong tool: [`precompile_templates.py`](overlay/utils/codegen/ipc/precompile_templates.py)
  precompiles them from the templates' paths instead, as upstream's
  `precompile` does. `version.h`, `version.cpp` and the tracepoints header
  (no tracing) are filled in with `sed`.
* **Logging**: libcamera logs to stderr, or to logcat with
  `LIBCAMERA_LOG_FILE=syslog` (bionic's `syslog()`).
* **The raw frames' stride.** The capture hardware can't align it to what the
  GPU needs, so libcamera would copy each frame, 16 MB for the largest.
  [`35-debayer-egl-stride.patch`](../../patches/external/libcamera-upstream/35-debayer-egl-stride.patch)
  has the shader find the image's bytes in a texture of another shape
  instead, one that Mesa takes for buffers of any size with
  [`86-debayer-egl-import-lines.patch`](../../patches/external/libcamera-upstream/86-debayer-egl-import-lines.patch),
  and [`30-shader-all-bits.patch`](../../patches/external/libcamera-upstream/30-shader-all-bits.patch)
  has it use all 10 bits of the pixels, not 8.
* **Speed.** [`82-debayer-egl-compute.patch`](../../patches/external/libcamera-upstream/82-debayer-egl-compute.patch)
  makes the RGB frames with a compute shader, which takes the Adreno 640 about
  148 instructions for each pixel, not 561 as the fragment shader. That is from
  Mesa's compiler; the time on the tablet is to be measured. libcamera logs it
  after 60 frames ("us/frame").
  [`80-debayer-egl-crop.patch`](../../patches/external/libcamera-upstream/80-debayer-egl-crop.patch)
  takes the middle of the sensor's image for frames with another aspect ratio.
* **Exposure.** [`20-softisp-frame-duration.patch`](../../patches/external/libcamera-upstream/20-softisp-frame-duration.patch)
  makes `FrameDurationLimits` work: frames can take longer in the dark.
  [`25-agc-flicker.patch`](../../patches/external/libcamera-upstream/25-agc-flicker.patch)
  adds `AeFlickerMode` and `AeFlickerPeriod`, against the flicker of lamps
  on 50 and 60 Hz mains.
  [`15-sensor-properties.patch`](../../patches/external/libcamera-upstream/15-sensor-properties.patch)
  tells libcamera how many frames the three sensors take to apply their
  exposure, gain and frame length: two, from stock's sensor data.
* **Errors.** [`40-debayer-egl-error.patch`](../../patches/external/libcamera-upstream/40-debayer-egl-error.patch)
  gives a frame back that the GPU couldn't process, marked as failed, instead
  of keeping its buffers.
  [`75-simple-failed-frames.patch`](../../patches/external/libcamera-upstream/75-simple-failed-frames.patch)
  does so for one that the camera subsystem couldn't capture, which mixed up
  the frames after it if there was a raw stream.
* **White balance.** [`27-awb-hold.patch`](../../patches/external/libcamera-upstream/27-awb-hold.patch)
  has `AwbEnable` keep the last values when it is turned off, for Android's
  lock, and [`67-ccm-hold.patch`](../../patches/external/libcamera-upstream/67-ccm-hold.patch)
  the last colour correction.
* **Results.** [`68-frame-metadata.patch`](../../patches/external/libcamera-upstream/68-frame-metadata.patch)
  reports the exposure, gain and duration that each frame had, and
  [`70-lsc-map.patch`](../../patches/external/libcamera-upstream/70-lsc-map.patch)
  the lens shading's gains (`LensShadingMap`, a new draft control).
* **Autofocus** for the rear camera, which the software ISP lacks:
  [`50-softisp-autofocus.patch`](../../patches/external/libcamera-upstream/50-softisp-autofocus.patch),
  which `setup.sh` applies. It measures the contrast in the middle of the
  picture and searches for the lens position with the most.
  [`84-softisp-af-sweep.patch`](../../patches/external/libcamera-upstream/84-softisp-af-sweep.patch)
  has it measure every frame while it does, without waiting for the lens at
  each step, and find the peak between the steps: in a simulation, it takes
  0.5 to 1 second at 30 frames per second. It takes libcamera's
  `AfMode` (manual, the default, auto and continuous), `AfTrigger` and
  `AfPause` controls, and reports `AfState`. The kernel needs the lens' driver
  (`CONFIG_VIDEO_DW9768`).
* **Regions.** [`55-softisp-zones.patch`](../../patches/external/libcamera-upstream/55-softisp-zones.patch)
  measures the brightness and the contrast in 16x12 zones, for focus on a part
  of the picture (`AfMetering`, `AfWindows`) and exposure for one
  (`AeMeteringMode`, and `AeWindows`, a new draft control).
  [`52-softisp-sensor-info.patch`](../../patches/external/libcamera-upstream/52-softisp-sensor-info.patch)
  corrects the exposure times and the crop in sensor modes other than the
  first.
* **Calibration** of each camera module, from its EEPROM, which the kernel has
  in `/sys/bus/nvmem/devices/cam-*`:
  [`60-softisp-calibration.patch`](../../patches/external/libcamera-upstream/60-softisp-calibration.patch)
  for the white balance and the lens shading,
  [`65-softisp-lens-position.patch`](../../patches/external/libcamera-upstream/65-softisp-lens-position.patch)
  for manual focus by distance (`LensPosition`); see [`../README.md`](../README.md).
  [`57-lsc-table-crop.patch`](../../patches/external/libcamera-upstream/57-lsc-table-crop.patch)
  has the lens shading follow the part of the sensor that a mode reads.

## Trying it

As root (`adb root`):

```bash
cam -l
LIBCAMERA_LOG_LEVELS='*:INFO' cam -c 1 -C10 -s width=1920,height=1080,pixelformat=RGB888 -F/data/local/tmp/cam-#.ppm
```

With autofocus, `af.yaml` being:

```yaml
frames:
  - 0:
      AfMode: 2
```

```bash
LIBCAMERA_LOG_LEVELS='AfContrast:DEBUG' cam -c 1 -C150 --metadata --script=af.yaml \
    -s width=1920,height=1080,pixelformat=RGB888
```

The log has the contrast and the lens position of each scan, and the
metadata `AfState`: 1 while it scans, 2 when focused, 3 if it failed.

`cam` doesn't limit the exposure time, so in the dark it gets about one frame
per second. For 15 to 30 frames per second, as the HAL asks for, add this line
to the script's first frame:

```yaml
      FrameDurationLimits: [ 33333, 66667 ]
```
