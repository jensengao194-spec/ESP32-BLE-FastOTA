#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum { FASTOTA_WATCHDOG_LIMIT = 5 };

/* Call from the application's startup task before starting normal services,
 * not from a dedicated TEST loader. Returns the consecutive watchdog reset
 * count on this image. At the limit, IDF invalidates the failing slot and
 * reboots into a verified peer. If that is unsafe or fails, the caller MUST
 * keep outputs off and run recovery only. Repeated calls in one boot are safe.
 * The trial boot check is still required and remains independent. */
unsigned fastota_watchdog_boot(void);

#ifdef __cplusplus
}
#endif
