# Trusted application protocols

How stock's libraries talk to Samsung's keymaster, Gatekeeper and fingerprint
applications, for HALs of this device's own. Read from the code of stock's
`gatekeeper.mdfpp.so`, `libskeymaster4device.so`, `libkeymaster_helper.so`,
`libbauthtzcommon.so`, `libbauthserver.so`, `libegis_fp_normal_sensor_test.so`,
its fingerprint service and, where named, its kernel. No code of theirs is here, and **nothing here has
been tried on the tablet**.

Numbers are little-endian and offsets are in bytes unless a line says
otherwise. All three use QSEECOM: a command and room for its response in one
buffer, the response right after the command.

## Keys and Gatekeeper

One application, `skeymast`, serves both. It signs the tokens Gatekeeper
hands out and checks them for the keys, so software KeyMint can't check a
token of its Gatekeeper, nor the other way round: **both HALs have to move to
it at once**, which means erasing /data.

### Messages

A command and its response are the same size: a 64-bit length, then DER. Stock
uses 0x2080 bytes each (up to 0x2000 of DER) for Gatekeeper, and 0x19080 each
(up to 0x19000 of DER) for keymaster. The messages, with explicit tags unless
marked:

```
Request ::= SEQUENCE {
    version       INTEGER,                      -- 3
    kmVersion     INTEGER,                      -- 40
    command       INTEGER,
    pid           INTEGER,                      -- the caller's
    int0      [0] INTEGER OPTIONAL,
    long0     [1] INTEGER OPTIONAL,
    long1     [2] INTEGER OPTIONAL,
    bin0      [3] OCTET STRING OPTIONAL,
    bin1      [4] OCTET STRING OPTIONAL,
    bin2      [5] OCTET STRING OPTIONAL,
    key       [6] OCTET STRING OPTIONAL,
    params    [8] SET OF Param OPTIONAL }

Response ::= SEQUENCE {
    version       INTEGER,
    command       INTEGER,
    pid           INTEGER,                      -- has to be the caller's
    error         INTEGER,
    int0      [0] INTEGER OPTIONAL,
    long0     [1] INTEGER OPTIONAL,
    bin0      [2] OCTET STRING OPTIONAL,
    bin1      [3] OCTET STRING OPTIONAL,
    params    [4] SET OF Param OPTIONAL,
    log       [5] IMPLICIT SEQUENCE OF OCTET STRING OPTIONAL }

Param ::= SEQUENCE {
    tag           INTEGER,                      -- keymaster tag, unsigned
    integer   [0] INTEGER OPTIONAL,             -- every type but the next
    blob      [1] OCTET STRING OPTIONAL }       -- BIGNUM and BYTES
```

Stock's Gatekeeper accepts octet strings of up to 0xc00 bytes. Both accept up
to 100 parameters in a response, and let only repeatable tags repeat.

### Gatekeeper

| | Enroll | Verify |
| --- | --- | --- |
| `command` | 0x201 | 0x202 |
| `int0` | User ID | User ID |
| `long0` | | Challenge |
| `key` | Current handle, or empty | Handle |
| `bin0` | Current password, or empty | Password |
| `bin1` | New password | |
| Response `bin0` | Handle, 58 bytes | Token, 69 bytes |
| Response `int0` | | Whether to enroll again |
| Response `long0` | Wait before a retry, in ms | Wait before a retry, in ms |

* The handle is as large as AOSP's `password_handle_t`, and the token is the
  packed `hw_auth_token_t`: version (0), challenge, user ID, authenticator ID,
  type and time (these two big-endian) and a 32-byte HMAC.
* Errors -603 and -300 are a wrong password or one tried too soon, not a
  failed call.
* The application keeps its count of failures in a file, through the file
  listener: stock syncs `/data/vendor/gatekeeper` after each call. So
  qsee-supplicant has to run, and serve that directory, before the first
  verification.
* When a command can't be sent, stock unloads the application and loads it
  again.

### Keymaster

The application is a keymaster 4 one, and its parameters are keymaster 4's
tags. *Blob* is a key blob as Android stores it, with stock's hash (below).

| Command | Number | Request | Response |
| --- | --- | --- | --- |
| Add entropy | 0x1 | `bin0` data | |
| Generate a key | 0x2 | `params` | `bin1` blob, `params` characteristics |
| Get characteristics | 0x3 | `key` blob, `params` application ID and data | `params` |
| Import a key | 0x4 | `int0` format, `bin0` key, `params` | `bin1` blob, `params` characteristics |
| Export a key | 0x5 | `int0` format, `key` blob, `params` application ID and data | `bin0` public key |
| Begin | 0x8 | `int0` purpose, `key` blob, `params` | `long0` handle, `params` |
| Update | 0x9 | `long0` handle, `bin0` data, `params` | `int0` bytes taken, `bin0` output, `params` |
| Finish | 0xa | `long0` handle, `bin0` data, `bin1` signature, `params` | `bin0` output, `params` |
| Abort | 0xb | `long0` handle | |
| Attest a key | 0xe | `key` blob, `params` | `int0` and `long0` which chain, `bin0` leaf certificate, `params` |
| Configure | 0xf | `bin0` `ro.build.type`, `params` | |
| Upgrade a key | 0x10 | `int0` 1, `key` blob, `params` | `bin1` new blob |
| Set the measurement | 0x13 | `bin0` `/system/tima_measurement_info` | |
| Import a wrapped key | 0x19 | `long0` password ID, `long1` biometric ID, `key` wrapping key's blob, `bin0` wrapped key, `bin1` masking key, `params` | `bin1` blob, `params` characteristics |
| Get HMAC sharing parameters | 0x1a | | `bin0` seed, `bin1` nonce (32) |
| Compute the shared HMAC | 0x1b | `bin0` and `bin1` each party's seed and nonce | `bin0` sharing check |
| Verify an authorization | 0x1c | `long0` challenge, `bin0` auth token, `params` | `bin0` verification token |

* **Configure** comes first. Stock tries up to five times, half a second
  apart. Each value goes in twice, under keymaster's tag and Samsung's own: OS
  version 0x300002c1 and 0x30000325, OS patch level (YYYYMM) 0x300002c2 and
  0x30000326, vendor patch level (YYYYMMDD) 0x300002ce and 0x30000332.
* Stock adds the creation time to the parameters of a new or imported key if
  it is absent.
* Begin, Update and Finish take the auth token as the parameter 0x900003ea.
  Begin also takes the time in ms as 0x60000320, and Update and Finish take a
  verification token as 0x90001450. Stock gives Update and Finish at most
  0x17c00 bytes of data at once.
* A verification token is DER: challenge, time, security level, parameters and
  HMAC.
* HMAC sharing is for two parties at most, and needs a key built into both.
  Software KeyMint can't have it, so sharing doesn't get around moving both
  HALs at once.
* Stock appends a SHA-256 to every blob it gets (0x2, 0x4, 0x10, 0x19). It
  checks it before 0x3, 0x5, 0x8, 0xe and 0x19, and leaves an upgrade to the
  application. It finds damage, not tampering.
* The measurement is only sent when Begin answers -920, and Begin is then sent
  again. AOSP has no such file. When the application asks for it is not known.
* Deleting keys and destroying the attestation IDs do nothing in stock.
* When a command can't be sent, stock unloads the application, loads it and
  configures it again.

**Attestation** uses keys made for each tablet in the factory, in `DAK/` on the
partition this tree mounts read-only at `/mnt/vendor/efs`. Stock adds the files
to the parameters: 0x900013fd `GAK_RSA.private`, 0x900013fe `GAK_EC.private`
and 0x900013ff `SAK_EC.private`, as they are stored, and 0x90001400
`gakrsacert0.der`, 0x90001403 `gakeccert0.der` and 0x90001406
`sakeccert0.der`. The response says which certificates follow the leaf:
`sakeccert0` and `1` when `long0` is 0, else `gakrsacert0` to `2` when `int0`
is 1, else `gakeccert0` to `2`. Stock's library can also write that
directory: it provisions keys (formats 0x65 to 0x68, command 0x1e) and, after
the HMAC is shared, moves a saved key box into it and deletes the original.
**None of that belongs in a HAL here**: those files can't be made again.

## Fingerprint

The tablet's sensor is an Egis ET713 (Samsung's sensor type 8). Stock has two
applications for that type, `securefp` and `dualfp`. This tablet uses
**`dualfp`**: the library takes it for the model in the sensor's device tree
node ("T865", on the Wi-Fi tablet too), and only the A505, A705, A707 and A805
can switch to the other, with control operation 0x5c.
The buffer is 0x1f41c0 bytes.

### Commands

A command starts with its number. Sizes include padding to 64 bytes. *ret* is
0 for success. *next* is the next step, below.

| Command | Number | Size | Response size |
| --- | --- | --- | --- |
| Prepare | 0x1 | 0x80040 | 0x80040 |
| Enroll, start | 0x2 | 0x180 | 0x40 |
| Enroll, capture | 0x3 | 0x40 | 0xfa040 |
| Enroll, finish | 0x4 | 0x40 | 0x6e040 |
| Identify, start | 0x5 | 0x8c5c0 | 0x1c0 |
| Identify, capture | 0x6 | 0x40 | 0xfa0c0 |
| Identify, finish | 0x7 | 0x40 | 0x6e040 |
| Cancel | 0xa | 0x40 | 0x40 |
| Control | 0xc | 0xfa140 | 0xfa040 |
| Token | 0xd | 0x480 | 0x440 |
| Convert a template | 0xe | 0x8c180 | 0x8c040 |
| Set the token key | 0xf | 0x440 | 0x80040 |
| Check the sensor type | 0x10 | 0x40 | 0x40 |

| Command | Its fields | Response |
| --- | --- | --- |
| Prepare | +8 step, +0xc calibration, +0x8000c its length | +0 next, +4 ret, +8 wait in ms, +0xc calibration, +0x8000c its length |
| Enroll, start | +8 step, +0xc user (0x100), +0x10c its number for the finger, +0x110 7, +0x114 store path (up to 100) | +0 next, +4 ret, +8 wait |
| Enroll, capture | +8 step | +0 next, +4 ret, +8 wait, +0xc what is wrong with the image, +0x10 progress in %, +0x1c template (up to 0x8c000), +0x8c01c its length |
| Identify, start | +4 which piece of the templates, +8 step, +0xc user, +0x10c templates (up to 0x8c000), +0x8c10c their length, +0x8c110 the user's secure ID blob (up to 0x400), +0x8c510 its length, +0x8c514 token (69) with the challenge, +0x8c559 store path | +0 next, +4 ret, +8 wait, +0xc IDs of the templates (up to 400), +0x19c their length |
| Identify, capture | +8 step | +0 next, +4 ret, +8 wait, +0xc what is wrong with the image, +0x10 why there is no match, +0x14 the finger, +0x38 updated template, +0x8c038 its length, +0xfa040 token (69), good only if the word at +0xfa085 is 1 |
| Finish, both | +8 step | +0 next, +4 ret, +0x10 wait, +0x14 data (up to 0x6e000), +0x6e014 its length |
| Cancel | +4 0x19 | +4 ret |
| Control | +4 argument, +8 operation, +0xc user, +0x10c data (up to 0xfa000), +0xfa10c its length | +0 next, +4 ret, +0xc data, +0xfa00c its length, which holds the room for it **before** the command is sent |
| Token | +4 token (69), +0x49 operation, +0x4d data (up to 0x400), +0x44d its length | +4 ret, +8 data, +0x408 its length |
| Set the token key | +4 wrapped key (up to 0x400), +0x404 its length | +4 ret, +8 the key for control 0x31, +0x80008 its length |

Identify takes the templates in pieces of 0x8c000 bytes, one start for each. A
piece that isn't full is the last.

Results (*ret*): 0x1c the calibration doesn't fit, 0x20 no match, 0x26 the
sensor is broken, 0x27 a bad image, 0x29 the finger can't be enrolled, 0x30
too long a wait. What is wrong with an image is in bits: 0x8000000 only a part
of the finger, 0x80000000 too little of it, 0x2000 dirt, 0x100 too slow, 0x2
too fast.

Control operations seen: 0x18 pause or resume, 0x2b begin enrolling (returns
the challenge, 8 bytes, big-endian), 0x2c end enrolling, 0x2d make the user's
secure ID blob, 0x2e get the authenticator ID from it (8 bytes, big-endian),
0x31 set the token key again, 0x41 SPI state, 0x50 battery temperature (tenths
of a degree), 0x51 and 0x52 load and save the background data (in pieces of
0xfa000), 0x57 whether the finger is lit (one byte), 0x58 the tablet's model ("T865", in
10 bytes). Stock loads the background data empty, and never saves it.
Stock's library also numbers calls that never reach the application: 0x53,
0x54, 0x5b and 0x5c.

### Next steps

The application drives the sequence. After Prepare, a start, a capture or a
finish, the HAL does the step the response asks for and sends the command
again, until the step is 0. The step in a command is 1, except that Prepare
and the starts send steps 4 and 0x28 back.

| Step | What to do |
| --- | --- |
| 0 | Go on to the next command |
| 3 | Wait for the finger to lift |
| 4 | Power the sensor off if identifying, wait for the finger, power it on |
| 5 | The capture starts: say if the finger is lit and the battery's temperature |
| 6 | The capture is done |
| 7 | Sleep for the wait given |
| 8 | Reset the sensor, then sleep for the wait given |
| 9, 0x3e | Power the sensor off, sleep for the wait given, power it on |

Steps 0x33, 0x37 to 0x3c and 0x46 are for other sensors or for gestures.

### Enroll and identify

1. Power the sensor on, load the application, then Prepare with the saved
   calibration (step 1) or without (step 2). Save what it returns.
2. Load the background data (0x51), and give it the token key.
3. To enroll: 0x2b for the challenge, Token with operation 1 for the token
   Gatekeeper signed, the start, captures until 100%, saving the template at
   the end, and the finish. Then 0x2d and 0x2e, as the authenticator ID
   changes, and 0x2c.
4. To identify: the start with the templates and the challenge, the capture,
   and the finish. Save the template if it was updated. The token goes to
   Android as it is.

Templates are encrypted by the application, so storing them is only a matter
of files. Their first word, big-endian, plus 0x74 is their length. Stock allows
four fingers a user. It keeps them in `/data/vendor/biometrics/fp`, and the
calibration and background data in `/data/vendor/biometrics/meta`. The factory's
calibration is in `/efs/biometrics/meta`, on the partition this tree mounts at
`/mnt/vendor/sec_efs`: read it, never write it. It is
`egis_calibration_data.bin`, 500,000 bytes, and is what Prepare takes when
there is no calibration in `/data` yet. The factory makes it with a target on
the sensor (control operation 0x13, scripts 0x3eb to 0x3f0), and stock's test
library overwrites it, so a HAL here leaves that operation out.

### The token key

The application signs a token with the key `skeymast` uses, which it gets
wrapped for it:

1. `skeymast`, command 0x203, not in DER: {command, input length, output
   length (0xa000), ret, input (0xa000) "authhat", output (0xa000)}, 0x14080
   bytes. The answer is written **over the command**, not in the response.
2. A second application, `authhat` (buffer 0x800): command 1 with the wrapped
   key (0x400: +4 key, +0x3ec its length; response 0x40), then command 2
   (0x40: +4 1 for `securefp`, 2 for `dualfp`), which answers with the key wrapped for
   the fingerprint application (0x400: key, +0x3e8 its length, +0x3ec ret).
3. That key goes to `dualfp` with command 0xf.

So fingerprints can only unlock keys once KeyMint is on `skeymast` too.

### The sensor

From stock's `et7xx` driver and device tree. Only the secure world talks to
the sensor (SPI, QUP SE0, TLMM GPIOs 0-3, which mainline must leave alone).
Linux has its power and reset, and nothing else: stock's "SPI clock" call only
keeps the tablet awake, and there is **no interrupt**.

* On: GPIO 6 (3.3 V regulator) high, 2.1 ms, GPIO 7 (reset) high, 1.1 ms.
* Off: GPIO 7 low, then GPIO 6 low.
* Reset: GPIO 7 low for 1.05 ms, then high.

The finger comes from the touchscreen. LineageOS tells stock's library when
the panel is lit, and that is what ends step 4. In AOSP 17 it is
`ISession.onUiReady()`, which comes once the light is on, and `onPointerUp()`
for step 3. Sensor position, from LineageOS: centre (800, 2386), radius 83
pixels, on the upright tablet. On the panel, a landscape one, that is
(2386, 800).

The light is stock's "finger mask": the panel at high brightness with ACL off,
from the frame that has the green circle, set after the panel's tearing effect
signal and undone the same way.

## What the kernel's driver allows

`qseecomtee` puts the command and the response in one buffer, one after the
other, and takes up to 16 MiB, so every command above fits. A command passed as
an input and output parameter comes back with what the application wrote over
it, for `skeymast`'s 0x203. A response passed as one goes to the application as
the caller filled it, for the fingerprint application's control operations.

## What is built from it

* **Gatekeeper and KeyMint HALs** ([`keymint/`](../keymint/README.md)): keys in
  the secure world, with shared secret and secure clock. It can't be all of Android 17's
  KeyMint, because the application is a keymaster 4 one. It has no attest keys
  (`ATTEST_KEY`), ECDH, Curve 25519, ML-DSA, remote key provisioning, or
  commands for `earlyBootEnded()` and `deviceLocked()`. keystore2's
  `km_compat` meets the same gap for old keymasters, and sends ECDH keys to
  software KeyMint.
* **Fingerprint HAL** ([`fingerprint/`](../fingerprint/README.md)): enroll and
  identify. The light under the finger is SystemUI's and the backlight's, as
  mainline's display driver has no finger mask.

The first thing to check on the tablet is the same for all of them: that
`skeymast`, `authhat` and `dualfp` load ([how](../qsee-supplicant/README.md)).
Then, whether `dualfp` takes the token that ends a lockout (Token, operation 1):
Android's has 0 for its challenge.
