# Cameras: stock's ISP tuning, decoded

The tablet's cameras are the S5K3M5 (rear, 13 MP), the S5K5E9 (rear, ultra
wide, 5 MP) and the S5K4HA (front, 8 MP). On stock, Qualcomm's CamX drives
them, and tunes its ISP (the Titan IFE, BPS and IPE) with Chromatix
parameter files from `/vendor/lib/camera`. With the mainline kernel, the
camera subsystem (CAMSS) delivers raw Bayer frames, and the processing is
libcamera's software ISP (GPU or CPU). [`tuning`](tuning) holds, for each
sensor, a libcamera tuning file with stock's tuning as far as the software
ISP takes it, decoded from the stock files by [`tools`](tools).

## Which stock files

CamX loads `com.<vendor>.tuned.<module name>.bin` for a sensor module, and
Qualcomm's `com.qti.tuned.default.bin` when there is none. Samsung ships one
for the S5K3M5 only (`com.samsung.tuned.lsi_s5k3m5.bin`); the S5K4HA and the
S5K5E9 run on Qualcomm's default, so their files here come from it. Samsung's
S5K3M5 tuning is Qualcomm's default with its own black level by gain, lens
shading, and two of the five colour correction matrices (2650-3100 K and
5900-9500 K); the AWB reference points and the gamma curve are Qualcomm's.

## The format

A Chromatix file is self-describing: after a header (`QTI Chromatix Header`,
the parser's version, `Parameter Parser V1.4.0` here), a section table (at
the offset at 0x98, its count at 0x9c; 24-byte entries: type, offset, size)
gives a symbol table (type 0), the data (type 1) and the tuning mode tree
(type 2). Each 72-byte symbol is an ID, a 32-byte name, a version
(major | minor << 16 | increment << 32), a group, and the offset and size of
its data. Top-level modules (`cc13_ipe`, `bls12_ife`, ...) have a group, the
tuning mode node they belong to: 1 to 5 are the defaults for the BPS, IFE,
IPE, software and statistics modules; the others override them for sensor
modes, use cases and scenes. Every value takes an 8-byte slot (32-bit values
in its low half; floats as IEEE single), structures are inline, arrays of
numbers are packed 4 bytes each, and lists and strings are a (count, symbol
ID) pair. The layout follows the description of go-chromatix2libcamera
(github.com/W-Floyd/go-chromatix2libcamera, MIT), whose code wasn't run here;
the reader in `tools/chromatix.py` is our own.

Modules select their data through a tree of triggers: DRC gain, HDR AEC,
LED (flash) index, AEC (lux index and gain ranges), then colour temperature
(CCT ranges). The values below are the defaults' (DRC gain 1, no HDR, no
flash).

## What the tuning files take

* **Black level** (`bls12_ife`, BLS 1.2): 1024 in 14 bits at unity gain
  (64 in 10 bits, the sensors' pedestal), which the software ISP takes on a
  16-bit scale: 4096. Stock raises it with the gain, to 1083 at 96x on the
  S5K3M5 (1111 at 256x in the default); libcamera has one level.
* **AWB**: the Bayesian AWB's colour temperature curve is each sensor's red
  and blue gains in lamp light, cool white, D50 and D65, and at about D75,
  from Samsung's white balance libraries (`P13QL_libTsAwb.so` for the rear
  cameras, `E08QL_libTsAwbFront.so`), which do stock's white balance. The
  reference points in the Chromatix files (`refPtV1`: ten of them, r/g and
  b/g) are the same generic ones in all of them, S5K3M5's included, and don't
  fit: at D50 they ask for a red gain of 1.98, where the front camera needs
  1.73. Only how far their fluorescent points (CW, TL84) are off the curve of
  the others is used, for how far off it the search goes. No colour
  temperature priors from stock: flat ones.
* **Colour correction** (`cc13_ipe`, CC 1.3): five 3x3 matrices, by CCT
  range (up to 2500 K, 2650-3100, 3300-4500, 4700-5500 and 5900-9500 K),
  rows summing to 1, in RGB order, at each range's middle (2500, 2875,
  3900, 5100 and 7700 K). Stock has a second, desaturated set for low light
  (lux index 381 to 825), which the software ISP can't switch to.
* **Lens shading** (`lsc34_ife`, LSC 3.4): 17x13 gain tables for R, Gr, Gb
  and B, by CCT, for three light levels; the files take the normal light
  level's (lux index 215 to 357; stock's bright light table is stronger, its
  low light ones weaker, against noise). The software ISP's grid is 17x17
  nodes over the frame, in UQ2.6 (64 is 1.0), for R, G and B: the rows are
  interpolated from 13 to 17, the greens averaged, and the few corner gains
  above 3.98 (the S5K3M5's red, up to 4.3) limited, for all three colours
  together, so that the corners aren't tinted.
* **Per-module calibration**: Samsung measured each camera module, and wrote
  the result to its EEPROM (16-bit little endian values): its levels of R, Gr,
  Gb and B under a reference light, tables of them over the image, and for the
  S5K3M5 the lens positions that focus at 1.2 m and at 0.1 m. The files have
  where they are, and the same values of the reference module that the tuning
  is for: the ratios are from the white balance libraries, the tables from the
  Chromatix files (`mod_lsc34_golden_cct_data`), and the distances from the
  autofocus library, `com.ss.stats.af.so`
  (`ConvertObjectDistanceToLensPos()`). The software ISP corrects the gains
  and the lens shading with the ratio of the two, as stock does, and focuses
  by distance
  ([60](../patches/external/libcamera-upstream/60-softisp-calibration.patch),
  [65](../patches/external/libcamera-upstream/65-softisp-lens-position.patch)).
  The rear camera's module is within 13 % of the reference; the ultra wide
  one, whose reference is Qualcomm's, is up to 60 % off, by more on one side
  than on the other.
* **Autofocus**, for the S5K3M5's lens: the position that stock's kernel
  starts the lens at, 299 of 1023, which is where it stays in manual mode and
  returns to if focusing fails, without a calibration (with one, it is the
  position for 1.2 m); and the end of stock's search, 399
  (`AFAlgoTuning`). The steps of the scan, 32 and then 8, are within the range
  of stock's (14 to 37, and 5 to 14). The software ISP has no autofocus of its own: it comes from
  [a patch](../patches/external/libcamera-upstream/50-softisp-autofocus.patch).

## What they don't

* **Gamma** (`gamma15_ipe`): stock's curve is a 257-point table in 10 bits,
  steeper than a power law in the shadows; the software ISP has a gamma
  exponent only (2.2 by default, a control), and no table in its tuning.
* **Noise reduction, sharpening, local tone mapping** (`abf34`, `anr10`,
  `tf10`, `asf30`, `ltm13`, ...): the software ISP has none of them. The
  camera HAL has its own noise reduction and sharpening ([`hal`](hal)).
* **Exposure** (`Metering`): the software ISP's AGC has its own targets.

## Regenerating them

From the stock vendor image's `/vendor/lib/camera`:

```
camera/tools/extract.py com.samsung.tuned.lsi_s5k3m5.bin s5k3m5.json
camera/tools/gen_libcamera.py s5k3m5.json 'S5K3M5 (rear, wide)' \
    com.samsung.tuned.lsi_s5k3m5.bin > camera/tuning/s5k3m5.yaml
```

and the same with `com.qti.tuned.default.bin` for the S5K4HA and the
S5K5E9. The tools only read the files.
