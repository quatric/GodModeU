#ifndef SDLOCK_H
#define SDLOCK_H

#include <coreinit/filesystem_fsa.h>

/* What the last sdlock_raw_open of the SD card had to do */
enum { SDLOCK_PLAIN, SDLOCK_LIFTED, SDLOCK_UNKNOWN_MOCHA, SDLOCK_REFUSED };
extern int sdlock_last;

/* FSAEx_RawOpenEx, except that the SD card also opens on Mocha builds that refuse raw SD access (#8).
 * Needs Mocha_InitLibrary first. */
FSError sdlock_raw_open(FSAClientHandle client, const char *dev, int32_t *handle);

#endif
