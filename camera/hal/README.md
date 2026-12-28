# The camera HAL

An `android.hardware.camera.provider` service (V4, with V4 devices) over
libcamera, whose software ISP makes RGB frames of the camera subsystem's raw
ones ([`../libcamera`](../libcamera/README.md)). libcamera has a HAL of its
own (`src/android`), but that needs a YUV stream of the ISP for each of
Android's streams, and the software ISP has one RGB stream.

| Android's camera | Sensor | Frames | Largest pictures |
| --- | --- | --- | --- |
| 0, rear | S5K3M5 | 4200x3120, or for wide pictures 4200x2364, and 2096x1184 up to 1920x1080 | 4160x3120, 4192x2358 |
| 1, front | S5K4HA | 3256x2448, or 3256x1836 for wide pictures | 3256x2442, 3232x1818 |
| 2, rear ultra wide | S5K5E9 | 2568x1932, or 2568x1446 for wide pictures | 2568x1926, 2560x1440 |

## How a frame goes

1. `CameraSession` queues a request to libcamera for each of Android's, with
   the controls that `ControlTranslator` makes of its settings.
2. The GPU draws each stream's NV12 picture straight from libcamera's RGB
   frame into the app's, screen's or video encoder's buffer (`GpuProcessor`):
   cropped, zoomed and scaled, with noise reduction, sharpening, and the
   app's tone curve if it has one. No picture is copied. Up to three streams of
   any of the sizes, and a photo, come from the same frame.
3. A raw stream gets the frame that the RGB one was made of: the CPU unpacks its
   10 bit pixels to 16 bits each (`RawFrame`). That is for all of the sensor, so
   that wide streams use the largest mode, too, while there is a raw one.
4. Photos are compressed on a thread of their own (`JpegEncoder`), with Exif
   data and a thumbnail, and come back on their own: the preview goes on
   meanwhile.

The camera only stops for a new configuration of streams if that needs another
sensor mode, or after three seconds without requests, to save power: the next
request starts it again, with the exposure, white balance and focus that it
had. libcamera, and with it the lens' supply, is only on while a camera is in
use.

## What it can do

It is a `LIMITED` device, with the `MANUAL_SENSOR`, `READ_SENSOR_SETTINGS`,
`MANUAL_POST_PROCESSING` and `RAW` capabilities:

* exposure: automatic, for all of the picture or a region, with a lock,
  compensation of 2 stops either way, 15 to 30 frames per second, and against
  the flicker of lamps; or the app's exposure time, sensitivity and frame
  duration;
* white balance: automatic, with a lock, for four kinds of light, or the app's
  gains and colour matrix;
* focus (rear): continuous, or on a trigger, in the middle of the picture or in
  a region; or at the app's distance;
* the app's tone curve; the lens shading's correction on or off, and its map;
* raw frames, in Android's `RAW_SENSOR` format, beside the other streams, with
  what a DNG file needs;
* video stabilisation, of the video or of all pictures (see below);
* zoom up to 4 times, in the middle; noise reduction and sharpening, off, fast
  or in high quality.

The distances come from the lens positions in the rear camera's EEPROM
([`../README.md`](../README.md)). Without them, it has no manual focus and so
no `MANUAL_SENSOR`. They are `APPROXIMATE`: the positions are the factory's, but
the lens also moves with the tablet's tilt and temperature. The focus range that
results report is a calculated depth of field.

A sensitivity of 100 stands for the sensors' lowest gain: theirs isn't
published. libcamera's frames have a gamma of 2.2, in 8 bits, which a tone curve
of an app takes back first: one that lifts the shadows a lot shows steps in them.

The colour matrices for DNG files are calculated from stock's tuning, for lamp
light and daylight (`DngColors`). The noise model is an estimate from the pixels'
size: the sensors' isn't published, and the values in stock's sensor data are
Qualcomm's defaults or give no noise at low gain.

Video in 3840x2160 comes from the main rear camera. Whether the GPU makes 30 such
frames per second is to be measured on the tablet.

There is no flash: the tablet has none. Not yet: reprocessing streams and faces.

Automatic flicker avoidance takes 50 Hz mains, unless
`persist.vendor.gts6lwifi.mains_hz` is 60.

## Video stabilisation

The lenses have no stabilisation of their own, so it is done in the picture, from
the gyroscope, which `Gyroscope` gets from Android's sensor service while an app
wants stable pictures. `Stabilizer` adds up its rates to how the camera was
turned at each of the sensor's lines, and lets a smooth camera follow. The GPU
then draws what that one would see, over a grid of 4 by 16 fields, so that lines
that the sensor read at different times are corrected on their own.

Stable pictures show 85% of the usual ones in each direction. The rest is the
margin: about 3 degrees either way for wide video of the main camera, and more
with zoom. Android's `ON` stabilises the stream for the video encoder,
`PREVIEW_STABILIZATION` the preview and photos too, so that they show the same.

Only turning is corrected, not moving sideways, which matters for near things.
The directions of the axes follow from Android's definitions and the cameras'
orientations. Should pictures shake more with stabilisation than without it,
`toImageAxes()` is the place to look.

## Testing

On the tablet:

* `VtsAidlHalCameraProvider_TargetTest`, Android's test of camera HALs;
* `gts6lwifi_camera_hal_test`, the geometry, the stabilisation, the tone curves, and
  the GPU's processing against its formula, with its time.

The HAL itself has only run on a PC so far, where the same Android test passes
with simulated cameras. Whether the pictures are upright, in the right
colours, and on time is for the tablet to show.
