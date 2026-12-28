# The camera HAL

An `android.hardware.camera.provider` service (V4, with V4 devices) over
libcamera, whose software ISP makes RGB frames of the camera subsystem's raw
ones ([`../libcamera`](../libcamera/README.md)). libcamera has a HAL of its
own (`src/android`), but that needs a YUV stream of the ISP for each of
Android's streams, and the software ISP has one RGB stream.

| Android's camera | Sensor | Frames | Largest pictures |
| --- | --- | --- | --- |
| 0, rear | S5K3M5 | 4192x3120, or 2088x1184 for wide pictures up to 1920x1080 | 4160x3120, 4192x2358 |
| 1, front | S5K4HA | 3248x2448, or 3248x1836 for wide pictures | 3248x2436, 3232x1818 |
| 2, rear ultra wide | S5K5E9 | 2560x1932 | 2560x1920, 2560x1440 |

## How a frame goes

1. `CameraSession` queues a request to libcamera for each of Android's, with
   the controls that `ControlTranslator` makes of its settings.
2. The GPU draws each stream's NV12 picture straight from libcamera's RGB
   frame into the app's, screen's or video encoder's buffer (`GpuProcessor`):
   cropped, zoomed and scaled, with noise reduction and sharpening. No
   picture is copied. Up to three streams of any of the sizes, and a photo,
   come from the same frame.
3. Photos are compressed on a thread of their own (`JpegEncoder`), with Exif
   data and a thumbnail, and come back on their own: the preview goes on
   meanwhile.

The camera only stops for a new configuration of streams if that needs another
sensor mode, or after three seconds without requests, to save power: the next
request starts it again, with the exposure, white balance and focus that it
had. libcamera, and with it the lens' supply, is only on while a camera is in
use.

## What it can do

It is a `LIMITED` device:

* exposure: automatic, with a lock, compensation of 2 stops either way, 15 to
  30 frames per second, and against the flicker of lamps;
* white balance: automatic, with a lock, or for four kinds of light;
* focus (rear): continuous, or on a trigger, in the middle of the picture;
* zoom up to 4 times, in the middle; noise reduction and sharpening, off, fast
  or in high quality.

There is no flash: the tablet has none. Not yet: manual exposure and focus,
raw and reprocessing streams, regions for metering and focusing, faces, video
stabilisation, and video in 4K, for which the frames are ready but not made
fast enough, probably.

Automatic flicker avoidance takes 50 Hz mains, unless
`persist.vendor.gts6lwifi.mains_hz` is 60.

## Testing

On the tablet:

* `VtsAidlHalCameraProvider_TargetTest`, Android's test of camera HALs;
* `gts6lwifi_camera_hal_test`, the geometry, and the GPU's processing against
  its formula, with its time.

The HAL itself has only run on a PC so far, where the same Android test passes
with simulated cameras. Whether the pictures are upright, in the right
colours, and on time is for the tablet to show.
