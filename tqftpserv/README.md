# tqftpserv

[tqftpserv](https://github.com/linux-msm/tqftpserv) at
eb4b9a04ff92d2753ededf32cc3b6ed287f6e29b (2026-10-27): the TFTP server the
modem fetches files from, and writes files to, over QRTR. Only the files
the Android build needs, with these changes:

* `log_info()` flushes stdout, which it writes to, rather than stderr, so
  that its lines reach the kernel log (`stdio_to_kmsg`) as they happen;
* `translate_readonly()` doesn't use the firmware search path uninitialized
  when it can't be read, write one byte past a buffer when a firmware name
  fills it, or leak a copy of the name for each remote processor.

db845c's copy (`device/linaro/dragonboard/shared/utils/tqftpserv`) dates
from 2020. Since then, upstream has fixed what this modem's firmware
depends on:

* the paths: modem firmware asks for its protection domains' images
  (`wlanmdsp.mbn`, the WLAN firmware) at the stock vendor partition's
  paths: `/readonly/vendor/firmware/` on SM8150, and
  `/readonly/vendor/firmware_mnt/image/` on SDM845. The old copy rejects
  both;
* partial reads (`rsize` and `seek`), which the old copy answers from the
  start of the file, and the empty packet that ends a read of a whole
  number of blocks, without which the modem times out and asks again;
* a window size of 1 when the modem gives none, where the old copy sends
  nothing after the first acknowledgement;
* writes: an error when a file can't be opened (the old copy doesn't
  answer at all), and the acknowledgement of a short last packet in
  window mode.
