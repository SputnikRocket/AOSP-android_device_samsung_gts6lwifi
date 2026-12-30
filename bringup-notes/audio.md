# Audio

The AIDL audio HAL with this device's primary module: the four speakers with
stereo that follows the rotation, stock's Sound Booster tuning (reimplemented
from its decoded values), the amplifiers' calibration and protection settings,
and the two microphones, with stock's processing for recordings (written from
measurements of its library; to be tested); a fast output for low-latency tracks beside a deep
buffer one for music, and one for 4.0 to 7.1.4 unmixed, on the four corners of
the screen; and a display's speakers over DisplayPort, with music to them
decoded by the ADSP (compressed offload; both to be tested). Bluetooth and USB
headphones play through AOSP's modules, without the speakers' tuning. A
surround sound of the HAL's own, which Settings turns on, for media on the
speakers, with a channel for each, and for Bluetooth, in place of stock's
Dolby Atmos: written from published methods, with a structure like that of
Dolby's library, of which it has no code or tables. A switch of its own has it
take sound with 4 or more channels too.

See also: the kernel tree's bringup-notes/audio.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-25 `c0b6300` **Use the device's partition sizes, audio config and a safe data wipe**
  On the tablet, the zap shader is in the firmware partition next to the
  remote processor firmware (a640_zap.mdt, .b00 to .b02), as assumed, and dtbo
  is 10 MiB, not 8. Note the stock partition sizes: the erofs images fit with
  room to spare.

- 2026-11-25 `e277cd4` **Carry the reused sepolicy, without Treble labeling violations**
  The build now stops at the SELinux Treble labeling check, enforced from
  board API level 202604: dragonboard's policy makes tinymix a coredomain and
  labels /system/bin/tinymix, and minigbm_msm's labels the system libdrm.so,
  none of which vendor policy may do. Copy both directories here without those
  (tinymix is db845c's audio mixer setup, which this device does not use;
  dragonboard's policy labels the vendor libdrm.so already) and build with the
  copies.

- 2026-12-01 `1cc0369` **Add the speakers' audio HAL: stereo on four speakers, by rotation**
  The tablet has four speakers, at the corners of its short edges, and the
  kernel's sound card has a channel for each (FL, FR, RL, RR). Stock maps
  stereo onto them by the screen's rotation, in Samsung's post-processing
  module on the ADSP, which mainline's audio drivers can't load.

- 2026-12-01 `758f981` **Wi-Fi and modem: Wait longer for the WLAN firmware, log rmtfs's requests**
  The modem could restart once at boot, 40 s after it started, and wlan0 then
  appeared after the Wi-Fi HAL had given up waiting (three times 10 s): Wi-Fi
  stayed off until turned off and on. Wait 20 s each time, about a minute in
  all. rmtfs, which serves the modem its file system, logged nothing during
  the modem's failed starts: run it with -v, which logs each request. Let
  rmtfs and tqftpserv write to the kernel log, and tqftpserv reach the
  firmware partition through its link, which it was denied.

- 2026-12-01 `663020d` **Fix the build, and replace the made-up HALs: health, thermal, power stats**
  Two build failures: the audio APEX couldn't list AOSP's effect libraries,
  which only AOSP's own audio APEX may see, so AOSP's APEX stays whole and
  this device's core service is installed in /vendor under the same init
  service name, which init runs in place of the APEX's; and tqftpserv's
  decompression stubs left a parameter unused. The HALs that reported made-up
  values are replaced: health by AOSP's HAL, which reads the fuel gauge and
  the USB port; thermal by this device's HAL over the kernel's thermal zones
  and cooling devices; and the power statistics HAL, with no rail monitors to
  read, is left out.

- 2026-12-01 `2761a8b` **audio: Place the speakers by Samsung's portrait names**
  Samsung names the four speakers front and rear, left and right in the stock
  firmware's natural orientation, which is portrait (the panel turned a
  quarter clockwise, ORIENTATION_270). The routing took the names in this
  build's natural orientation, landscape as the panel is scanned out, a
  quarter turn away: it put the front pair along the bottom edge, so each end
  of the tablet had one speaker of each channel.

- 2026-12-01 `b398c78` **Mount Samsung's /efs read-only, for the speakers' calibration**
  Samsung's factory measured each speaker for Cirrus's speaker protection and
  left the measurements on sec_efs (stock's /efs), in cirrus/. Mount it at
  /mnt/vendor/efs as persist is: read-only, without replaying its journal,
  never written; and nofail, as nothing needs it to boot. Its owners and modes
  are stock's: cirrus/ is audioserver's, the rest isn't, so the audio HAL,
  which reads the calibration, can't read the rest.

- 2026-12-01 `3914e4b` **audio: Load and calibrate the speaker protection**
  As stock does, run Cirrus's speaker protection on the four amplifiers' DSPs
  (SpeakerAmps.h). When the HAL starts, a thread preloads it on them, which
  returns once the firmware is loaded, and reads each speaker's calibration
  from /efs: the resistance and temperature Samsung's factory measured, or
  stock's defaults. From the next stream on, the amplifiers play through their
  DSPs (PCM Source: DSP, both DSP inputs on the amplifier's slot), and the
  calibration is written to the firmware's coefficients each time the stream's
  PCM is prepared, as stock writes it each time the DSPs start: they are
  volatile, so the DSP has to run.

- 2026-12-01 `0516f2d` **audio: Wait for the speaker protection's controls**
  Preloading a DSP returns once its firmware is loaded, but wm_adsp adds the
  firmware's controls afterwards, from a work queue: looking for them at once
  could find none, and turn the protection off. Look for them for up to 5
  seconds.

- 2026-12-02 `200e852` **audio: Install the core service in an APEX of its own**
  check_vintf rejected the build: AOSP's Bluetooth audio provider, which the
  service links, installs a VINTF declaration of
  IBluetoothAudioProviderFactory/default with itself on /vendor, and AOSP's
  audio APEX declares it too. Install the service as AOSP's is: in a vendor
  APEX, with the libraries it links, whose declarations an APEX doesn't
  install. AOSP's audio APEX still provides the effects, their service and the
  declarations.

- 2026-12-02 `d99337b` **Mount Samsung's /efs at /mnt/vendor/sec_efs**
  Stock, and LineageOS, mount sec_efs at /efs and another partition, efs, at
  /mnt/vendor/efs: name the mount point after the partition, so that the path
  doesn't mean another one here.

- 2026-12-02 `b323524` **audio: Put the speakers where the tablet says they are**
  A rotation test with FL and FR playing: in the natural orientation the left
  channel was silent and the right came from both bottom speakers; a quarter
  turn counter-clockwise, left came from the bottom right and right from the
  top right, as held, which are the natural bottom edge's left and right ends.
  So FL and FR are the bottom edge's, FL on the right and FR on the left, and
  RL and RR the top edge's. The calibration suffixes agree: "b" for the bottom
  edge (FL, FR), "r" for the left end (FR, RR).

- 2026-12-02 `eb859f4` **audio: Play at stock's gain, and log how the protection is doing**
  The speakers were very quiet, and two of them went silent after a volume
  change, with no error from the amplifiers. Stock's speaker path sets each
  amplifier's gain to 17 (17.5 dB; "Analog PCM Volume" on mainline), which its
  tuning of the protection goes with; ours kept the default, 0.5 dB. Set
  stock's once the speakers play through the DSPs, and leave the default when
  they play unprotected. At each standby, log each speaker's protection
  status.

- 2026-12-06 `e1044f5` **audio: Put the speakers back where Samsung's names put them**
  This reverts commit b323524022f6f3290df1ab3cf7efd3288eff227b.

- 2026-12-07 `992ed83` **audio: Stock's media volume steps and amplifier settings**
  Media on the speakers gets stock's volume steps, from Samsung's volume table
  for them (ro.vendor.audio.soundbooster.volume_table): -43 dB at step 1 to 0
  dB at step 15, 6 to 10 dB louder than AOSP's at the low steps and within 2.5
  dB of them from step 9 up. Stock's policy has no volume curves of its own
  for this: Samsung's audio policy applies the table. The other streams and
  devices keep AOSP's curves, as on LineageOS.

- 2026-12-07 `67e210b` **audio: Report the speaker protection per stream**
  The protection's log (the highest temperature and excursion, and how often
  they went over their limits) covered every stream since the DSPs started, so
  a reading of 151 degrees and its over-temperature counts couldn't be placed.
  As stock's cirrus-bd.c does, clear it after each report, and log the status
  right after the calibration too, before audio flows. If the firmware doesn't
  let the log be cleared, the HAL says so once.

- 2026-12-07 `f2a8573` **fstab, sepolicy: Firmware owned by root, an adoptable microSD, and wakeup source labels**
  The firmware partition was mounted for system (uid 1000), so the kernel's
  firmware loader, which reads as root, needed a permission override, which
  SELinux forbids the kernel: mount it as stock does, owned by root with group
  system; Android only shows a public volume to apps if its disk is adoptable,
  and the microSD card was mounted for the system only: make it adoptable;
  label the wakeup sources whose names system_suspend reads, the new charger's
  power supply, and the kernel's firmware search path, which tqftpserv reads;
  the Wi-Fi HAL sets the WLAN versions' properties.

- 2026-12-07 `5a5faea` **audio: Cap the speakers at stock's media step 12**
  The speakers rattled above media step 12 of 15, stock's -8 dB. Spread
  stock's media steps up to there over the slider's 15 steps, so that its top
  is step 12's level, and cut AOSP's other speaker curves off where they reach
  -8 dB, spread over their whole range the same way.

- 2026-12-08 `5384396` **audio: Record the microphones**
  The tablet's two microphones are on the CS48L33 codec, which the kernel now
  drives (mainline's CS48L32 driver), with the ADSP's MultiMedia2 stream
  recording them from Quinary MI2S. Record them in the primary module, in
  place of the silent stub: route them as stock's mixer paths do (ASP1's first
  channel the sub microphone, its second the main one, as stock's stereo
  paths), with stock's 40 Hz high-pass filter, input ramp and gains (15 dB, 11
  dB for stereo, and 16 dB more for voice recognition). Mono is the main
  microphone, as on stock. Offer stereo as well as mono.

- 2026-12-08 `268b6eb` **audio: Restore stock's speaker volume range**
  This reverts commit 5a5faeaf18cb2fce3b43133a6f114a0f459e52b4.

- 2026-12-08 `acbbdb4` **audio: Stock's exact media volume steps on the speakers**
  Stock's Sound Booster effect for the speakers carries its table of volume
  steps (spkVolume in libsamsungSoundbooster_tdm.so): for media, -43, -38.1,
  -33.2, -29.4, -25.7, -22, -18.8, -17, -14.2, -11.5, -10, -8, -5.5, -2.9 and
  0 dB. LineageOS's tree records them rounded to whole decibels; take them
  exactly.

- 2026-12-13 `9560f7b` **audio: The speakers' tuning, from stock's Sound Booster**
  Stock tunes the speakers with Samsung's Sound Booster effect: for media, an
  equalizer for each speaker, then dynamics that depend on the volume,
  compressing more as it rises. Write that processing, from a static analysis
  of stock's engine (lib_SoundBooster_ver_Quad_1000.so, its "Music" mode) and
  of the tuning it is given for this tablet: each speaker's equalizer: eight
  peaking filters (Zolzer's, Q the centre over the bandwidth), different for
  each speaker; a Butterworth high-pass filter at 75 Hz, 4th order, before the
  bands and again after them; a slow boost of quiet passages: the peak over
  the last second, smoothed, on a curve that lifts levels under -15 dB by up
  to 3 dB; twelve bands' dynamics; a full-band compressor; a peak limiter; and
  the volume step's gain.

- 2026-12-13 `b40eaf4` **audio: Tune the speakers for the volume**
  Apply the speakers' tuning to their stream, after the routing, so that each
  speaker gets its own equalizer, with the dynamics of the volume step.
  AudioFlinger mixes the tracks at their volumes and gives each track's volume
  in the stream's metadata with every change: the step is the loudest track's.
  With no tracks, the last step stays.

- 2026-12-13 `935bb0a` **audio: Separate the microphones' channel masks with a space**
  The AIDL HAL reads the audio policy configuration with its own schema, where
  channelMasks is a list separated by white space: the comma made one invalid
  mask, and the HAL aborted at start, so Android never finished booting.

- 2026-12-13 `e15e311` **audio: Give the microphones' device port a profile**
  With the AIDL HAL, a device port's configurations must match one of its
  profiles: the microphones' port had none, so the HAL rejected every
  configuration Android asked of it, no input stream was opened, and
  recordings came out empty. Give it the microphones' format: 16-bit, 48 kHz,
  mono or stereo.

- 2026-12-14 `2234d1a` **audio: A switch for the speakers' tuning**
  Read vendor.audio.speaker_tuning at each start of the speakers' stream: set
  to false, the stream plays without the tuning (and without its delay), to
  compare by ear. On unless set.

- 2026-12-15 `bd5d97b` **audio: Limit the top two volume steps 3 dB lower**
  With stock's speaker tuning, the speakers rattled at step 14: its equalizer
  lifts the bass around 155 Hz by 5 dB, and the compressor and the quiet
  passages' boost add to it. Without the tuning they played clean to step 15.
  Hold peaks to -3 dB rather than 0 dB at steps 14 and 15, and keep the rest
  of stock's tuning.

- 2026-12-15 `6d43f8c` **audio: Cap the bass lower at the top three volume steps**
  With the -3 dB limiter at steps 14 and 15, step 14 was still the first bad
  step, and step 13 already strained with bass-heavy music; with the tuning
  off, the speakers play clean to step 15. The strain is the bass: every
  speaker's equalizer lifts about 155 Hz by 5 dB, and stock lowers each band's
  cap as the volume rises but stops at step 11. Carry stock's trend on: the
  two bass bands (up to 376 Hz) 2, 4 and 6 dB lower at steps 13, 14 and 15
  than at step 12, and the next two (376 to 900 Hz) 1, 2 and 3 dB lower.

- 2026-12-15 `d90b5b1` **Comments give reasons, not the history that found them**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice, without the history of
  how it was found. Comments only.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.

- 2026-12-15 `a47177e` **audio: Run the speakers' filters in lockstep, and skip what can't count**
  Speed-ups that leave the speakers' output exactly as it was: The four
  speakers' biquads (eight equalizer filters and the two high-pass filters,
  before and after the bands) run in lockstep. Each speaker's recursion is
  still the same arithmetic, but the four now overlap, where each used to wait
  on its own previous sample.; Each band keeps only the bins its weights
  cover. Its level and the bins' gains no longer loop over all 257 bins for
  every band. The terms skipped were exact zeros.; The quiet boost's one-
  second peak hold keeps its maximum as peaks come and go, rather than
  searching 200 blocks every block.; Each detector computes only the level it
  uses: peak or RMS, not both.

- 2026-12-15 `8837b39` **audio: A real FFT for the bands, and the biquads two to a vector**
  The bands' short-time spectra came from a 512-point complex FFT of a real
  frame, and back through another. They now come from a real FFT built on a
  256-point complex FFT, about half the work each way: the even samples go in
  as the real parts and the odd ones as the imaginary parts, and each bin is
  separated from its mirror; the complex FFT keeps its real and imaginary
  parts apart, so its butterflies vectorize (NEON, four floats); its first two
  stages take no multiplications, and the later stages read their twiddles in
  order. The bands work on the 257 bins directly, with no mirrored half to
  fill in before the inverse.

- 2026-12-15 `516b7f5` **audio: A sound card period for each of AudioFlinger's bursts**
  AudioFlinger sizes its buffer from the HAL's nominal latency, which AOSP's
  default rounds up to a power of two: 36 ms made 2048 frames, more than the
  speakers' whole buffer (four 10 ms periods, 1920 frames). Each write then
  waited out every period, so the stream woke at each of the ADSP's 100
  interrupts a second; the microphones' likewise.

- 2026-12-20 `b1a9bca` **audio: Play an external display's speakers over DisplayPort**
  A display on the USB-C port played no sound: the audio HAL had no output for
  it, and Android didn't know it was there.

- 2026-12-20 `2461e14` **audio: A fast primary output for low-latency tracks, and a deep buffer for media**
  The speakers had one output, with 20 ms periods: too long for AudioFlinger's
  fast mixer, so apps asking for low latency (games, instruments, AAudio and
  Oboe) got the normal mixer's.

- 2026-12-20 `442ec06` **audio: Size AudioFlinger's buffer from the stream's flags**
  Module::calculateBufferSizeFrames() takes the stream's I/O flags as well, so
  the override no longer built. Pick the period from the flags, as the streams
  do, instead of telling the outputs apart by latency.

- 2026-12-20 `7be642c` **audio: Play music from the deep buffer output**
  The audio policy puts music on the deep buffer output only with
  audio.deep_buffer.media set; without it, music played from the primary
  output in 5 ms periods, four times the wakeups of the deep buffer's.

- 2026-12-20 `126e631` **audio: Stock's equalizer caps again at the top three volume steps**
  The lower bass caps at steps 13, 14 and 15 did not help: step 14 still
  strains with bass-heavy music. Go back to stock's caps there; the -3 dB
  limiter at steps 14 and 15 stays.

- 2026-12-21 `01245a2` **audio: Separate the speakers' route's sources with a comma**
  A route's sources are a list separated by commas, in the 7.0 format as
  before it, as port names have spaces: the HAL read "primary output deep
  buffer output" as one port, which it doesn't have, and stopped at start.

- 2026-12-21 `a82e180` **audio: Music to an external display, decoded by the ADSP**
  Android's compressed offload, for an external display's speakers over
  DisplayPort: MP3 goes to the sound card's compressed playback device (the
  ADSP's MultiMedia5 stream) as the file has it, into a buffer of 256 KiB, and
  the ADSP decodes it and plays it to its DisplayPort port. The processor
  sleeps between writes, seconds apart, rather than decoding and mixing every
  20 ms. The ADSP applies the volume, as Android has none to apply to
  compressed data, and counts the frames played.

- 2026-12-21 `893bfe0` **audio: USB headphones and DACs, with AOSP's USB module**
  AOSP's default HAL serves the USB module from the audio policy's
  configuration: include AOSP's, so that Android plays to USB headsets,
  headphones and DACs as it connects them, as it does to Bluetooth ones,
  without the speakers' tuning.

- 2026-12-21 `3915b0b` **audio: Name the offload stream's device helpers apart from close()**
  The HAL didn't build: the stream's own close() hid the one of the interface.

- 2026-12-22 `68365ef` **audio: 10 ms periods for the primary output**
  The primary output (touch sounds, notifications, games) was silent: the
  kernel only gives the ADSP's streams periods in steps of 10 ms, and the 5 ms
  asked for left the HAL with the wrong buffer size, which stopped the PCM
  right after each start.

- 2026-12-23 `c90a10b` **sepolicy: A property type for the user's choices in the settings app**
  Vendor processes may read what the settings app sets: the surround sound,
  and the sunlight boost, whose read was denied.

- 2026-12-23 `81eb3ab` **audio: Surround sound, for media on the speakers and for Bluetooth**
  Processing of the HAL's own, where stock has Dolby Atmos: voices, sides and
  ambience told apart and placed around the listener, an even loudness and
  tone. On the speakers' deep buffer output, and in the Bluetooth module's
  port to the Bluetooth stack.

- 2026-12-23 `2359089` **settings: Surround sound, in Settings' sound page**
  A switch, and Auto, Movie, Music and Voice.

- 2026-12-24 `f4199c2` **audio: Four channels for the four speakers, and for the surround sound**
  All sound for the speakers goes through the four corners of the screen, which
  the rotation puts on the speakers. The surround sound makes a channel for
  each, from stereo as well: voices from all four, the sides mostly at the top,
  the ambience mostly at the bottom.

- 2026-12-24 `8432268` **audio: An output for 4.0 to 7.1.4 on the speakers**
  Android mixed a film's 5.1 to stereo. It now gives it to the HAL as it is, for
  one app at a time.

- 2026-12-24 `182a8a8` **audio: The surround sound plays from all four speakers, and only from stereo**
  All four are about as loud as each other, where the sides came mostly from the
  top. Sound with more channels goes without it, through the rotation and the
  speakers' tuning.

- 2026-12-24 `1893cea` **audio: The surround sound can take 4 or more channels, if the user wants**
  With a property of its own, off at first. Each channel then plays at both ends
  of its side of the screen, louder at its own.

- 2026-12-24 `f618ab0` **settings: A switch for the surround sound with 4 or more channels**
  On the Surround sound page, under the modes.

- 2026-12-24 `09beee2` **audio: Turn the surround sound on without a gap**
  The plain sound faded out before the processed one started: a click.

- 2026-12-24 `415abff` **audio: Connect a display's speakers as HDMI**
  Android has the DisplayPort jack as HDMI audio, and found no port for it: the
  sound stayed on the tablet.

- 2026-12-24 `d293f63` **audio: Fit the Bluetooth module to Android 17 QPR2's**
  AOSP's base module takes one more argument, and a stream may have another
  rate than the Bluetooth session: the surround sound is made for the stream's.

- 2026-12-24 `106d69f` **audio: Play on after a stream has run empty**
  A stream that ran empty was stopped, and prepared again with the amplifiers:
  a click. The new kernel base made that more likely, as it reports the
  position exactly. Such a stream is now silent until the next write, and
  plays on.

- 2026-12-24 `9ce019b` **README: Format the sources as AOSP does**
  The lines that had grown past 100 columns, and some alignment. Only white
  space changes.

- 2026-12-25 `af021dd` **settings: Run the tablet's settings app as itself, not as the system user**
  The settings app ran as the system user, for two things: the charging policy
  and three properties. It has a user ID and an SELinux domain of its own now.

- 2026-12-25 `d38f028` **boot: Leave out what Android 17 has as its default**
  With the launch level at 37, more is Android's default, and nothing here has
  to ask for it: device features, properties, and build variables.

- 2026-12-25 `12e2cb0` **audio: Let Android connect an external display's speakers**
  The kernel's jack and Android's connection were right; the refusal was in
  the HAL's base class.

- 2026-12-25 `302447e` **audio: Play on in silence if the display's port doesn't start**
  The stream is now prepared as it starts, so that a port that doesn't start
  is found out there.

- 2026-12-27 `07bd875` **audio: Give the amplifiers stock's noise gates**
  From stock's device tree: in silence, the amplifiers turn down to nothing.
  To be tested: no hiss in a silent pause, and no pumping or lost starts of
  sounds at a low volume.

- 2026-12-27 `f5989f4` **audio: Log the speaker protection's start only once**
  Its 40 reads on the amplifiers' I2C bus came before each sound.

- 2026-12-27 `2d52c9b` **audio: Play a stream to its end when it drains**
  The last 16 to 32 ms stayed in the tuning and the surround sound. Tried with
  the HAL's stream on a PC, on a made-up sound card.

- 2026-12-27 `6bcac9a` **overlay: Offer the microphone and camera switches**
  Android's privacy switches, which cut every app off from the microphones or
  the cameras, are off unless the device says it supports them. The framework
  does the work: no driver or HAL is involved.

- 2026-12-27 `b0d2a22` **audio: Add stock's processing of recordings, for the microphones**
  Stock's recordings are up to 30 dB louder in quiet, with less wind and hiss.
  The same, written from measurements of its library (lib_SamsungRec), run on a
  PC: the library itself isn't used.

- 2026-12-27 `b67f08b` **audio: Record with the microphones' tuning**
  For plain recordings and videos only. To be tested: a voice at 1 and 3 m, a
  loud sound and the quiet after it, and wind, each next to a recording with
  `setprop vendor.audio.mic_tuning 0`.

- 2026-12-27 `33ac835` **audio: Give each speaker its own equalizer, not the opposite one's**
  Stock's tuning file has them as sets A to D, taken for FL, FR, RL and RR; its
  engine, run on a PC, plays them the other way round: A on RR, D on FL.

- 2026-12-27 `5137de4` **audio: Work the speakers' dynamics as stock's engine does**
  Next to stock's engine, run on a PC, ours had up to 25 times its distortion
  of full-scale bass (6.6 % at 75 Hz, against 0.26 %) and played it up to 2 dB
  louder, which is likely what clicks at steps 14 and 15. Split and scale the
  three lowest bands in time, as stock does, and match its levels: tones come
  out within 0.4 dB of stock's, with its distortion. To be tested on the
  tablet: loud, bass-heavy music at steps 13 to 15.

- 2026-12-27 `d8bfa71` **audio: Stock's limiter at the top two volume steps again**
  The -3 dB there was against the rattle, which the two changes above should
  cure. If the speakers still rattle, `limiterDb` in `SpeakerTuning.cpp` is
  where to turn it back.

- 2026-12-28 `d694f63` **audio: Surround sound for the 24-bit Bluetooth codecs, too**
  It was only applied to 16-bit sound: with aptX HD, LDAC and LHDC the setting
  did nothing. Tried on a PC with the module on a made-up port.

- 2026-12-28 `25f1134` **bluetooth: Calls and the microphone over Bluetooth headsets**
  The hands-free profile had no ports in the audio policy, and its sound was
  left to a link between the controller and the ADSP that nothing sets up. It
  goes over HCI now. To be tested with a headset, first that the controller's
  firmware sends the sound that way.

- 2026-12-28 `a944403` **audio: Play and record again after the ADSP restarts**
  Found by reading the kernel's code: the HAL's open mixer kept the ADSP from
  coming back at all. To be tested: make the ADSP crash while music plays, and
  see that the sound comes back, with "speaker protection loaded" in the log.

- 2026-12-28 `44c685b` **audio: Play 24 bits on the speakers**
  With the kernel's commit of the same day. To be tested: the speakers are as
  loud as before.

- 2026-12-28 `2a265a2` **audio: Cancel the speakers' echo in calls**
  On a PC, with a made-up room, the echo comes out at least 20 dB quieter, and
  the voice as loud as it was. Needs `patches/apply.sh` before the build. To be
  tested: a video call on the speakers, at a high volume, where the other side
  doesn't hear itself.

- 2026-12-28 `ddedea3` **audio: Share the microphones' settings**
  Between recordings and the hotword's DSP, for the next ones.

- 2026-12-28 `9541533` **audio: Take the hotword firmware from stock**
  `extract-files.sh` has to be run again.

- 2026-12-28 `f2ea284` **audio: Add a sound trigger HAL, for hotwords**
  Needs the kernel's commits of the same day. Its DSP code was tried on a PC,
  against a stand-in for the sound card. To be tested: recordings sound as
  before; `dumpsys soundtrigger_middleware` lists the HAL; and, with an app that
  brings a model of Google's kind, a hotword with the screen off. Without such an
  app, nothing listens.

- 2026-12-28 `349a64c` **audio: Let the ADSP play on USB headphones**
  A switch in the sound settings, off at first. Needs the kernel's commits of the
  same day; without them, it does nothing. To be tested, with the switch off, that
  USB headphones play as before, and with it on, that `logcat` has "the ADSP plays
  on", with sound, pausing, unplugging while it plays, and a headset's microphone.

- 2026-12-28 `094b28b` **audio: Play more formats on displays**
  Needs the kernel's commits of the same day; without them, all is stereo as
  before. The reading of the EDID was tried on a PC. To be tested, with a display:
  `logcat | grep populateConnectedDevicePort` lists its formats; a film with 5.1
  on a receiver or TV that has it, each channel from its own speaker; a 96 kHz
  file in an app that plays it unmixed; and notification sounds meanwhile.

- 2026-12-28 `7c8a343` **audio: Record in high resolution**
  Needs the kernel's commits of the same day: without them, apps that record in
  floating point get silence. The tuning's tests pass on a PC. To be tested:
  usual recordings as before, and an app that records 24 bits at 96 kHz, alone
  and while another one records.

- 2026-12-28 `2c947a7` **audio: Let the surround sound go by the tablet's pitch**
  Tried on a PC only. Without a pitch, its output is the same as before, to the
  bit, from stereo and from 5.1, in all modes.

- 2026-12-28 `c1a7f6d` **audio: Read the tablet's pitch for the surround sound**
  The sensor's code was tried on a PC, against a stand-in for the sensor
  service. To be tested, with the switch on and media playing: `dumpsys
  sensorservice` lists the accelerometer as active for the audio HAL
  (aidl_client_pid_...), and no more some seconds after the sound ends.

- 2026-12-28 `fd4be49` **settings: Add a switch for the surround sound to follow the tilt**
  To be tested: a film with voices, with the tablet flat on a table, on a stand
  and in the hands, in both orientations: the voices stay in the middle of the
  screen, moving it makes no clicks, and with the switch off, all is as before.
  How far away the listener is, and how far off the screen's middle, is a guess:
  `kListenerMetres` and `kFlatDegrees` in `SurroundSound.cpp`.

- 2026-12-29 `3d73a2d` **audio: Fix the build**
  Found with the first build with Android since the sound trigger HAL and the
  echo canceller were added.

- 2026-12-30 `172e57b` **audio: Declare the HAL in its own APEX, with the USB module**
  servicemanager refused the USB module in build 181's logs, as nothing
  declared it, so Android had no USB audio HAL. AOSP's audio APEX declared the
  other modules, which run from this device's: 5 tests of
  vts_treble_vintf_vendor_test failed. Android 17's Soong puts the right files in
  both APEXes, in a test of its own; not built with Android yet. To be tested:
  sound at all, sound effects, USB headphones, and vts_treble_vintf_vendor_test.

- 2026-12-29 `23caade` **audio: Fix the distortion's measurement in the speaker tuning's test**
  All of the HAL's tests that run on a PC pass there with Android's kind of C++
  library (libc++) as well now.

- 2026-12-30 `8a0285a` **audio: Give the ADSP 24-bit samples in the upper bytes**
  Build 181's speakers were 45 dB too quiet, and right with 16 bits. Needs the
  kernel's change of the same day, and the kernel needs this one: with only one
  of them, the speakers are silent. To be tested: the speakers' level as with 16
  bits, a display's direct sound, and a recording in high resolution.

- 2026-12-30 `251ceb4` **audio: Run the hotword DSP's test without libtinycompress**
  It passes on a PC without the library.

- 2026-12-30 `d119025` **audio: Let the echo canceller's test learn the echo first**
  The tablet's failure happens on a PC too with Android's kind of C++ library,
  to the last digit. In a real call, too, a voice that speaks over the other
  side right from the start can be held back until the echo was heard by itself.

- 2026-12-30 `6e1ffb3` **docs: Correct how to check the sound trigger HAL**
  "Modules have not yet been enumerated" is no fault.
