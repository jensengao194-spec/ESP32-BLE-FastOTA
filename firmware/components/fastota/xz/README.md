# XZ Embedded subset

The files in this directory come from [Tukaani XZ Embedded](https://github.com/tukaani-project/xz-embedded/tree/52f2742ffcc8e19ad8fed94c03b8b16337b28bd0), under its original [0BSD license](COPYING). The FastOTA project license does not apply to this third-party code.

FastOTA compiles only the preallocated, multi-call LZMA2 decoder and CRC32. The only changed upstream file is `xz_dec_lzma2.c`. It caps the in-memory dictionary at 16 KiB (32 KiB with RV bulk, falling back to 16 KiB on allocation failure), tracks the full stream offset independently of dictionary resets, and asks `fastota_history` for older references. That function refuses reads outside the already verified prefix of the inactive partition. BCJ and other output filters are deliberately excluded because XZ history must refer to the same bytes that reached flash. This specialization is for the FastOTA receiver only.

On ESP32-C3, three hot functions use IRAM and the XZ CRC interface is
implemented by the ROM CRC32 function in `../fastota_crc32.c`. Host tests
link the upstream portable `xz_crc32.c` instead. CRC32 parameters and wire
data are identical.

On the RV bulk build the symbol loop keeps its range, code and input cursor
local and writes them back at the end of each call, including on a rejected
match distance. It uses the same dictionary allocation, history bounds,
stream checksum and XZ01 format. This also works with older senders.
