#ifndef STEALTH_H
#define STEALTH_H

#include <stdbool.h>
#include "gmu_types.h"

/* uStealth hides a drive from the Wii U (so it doesn't offer to format it) by ending the drive's first sector with
 * 55 AB instead of 55 AA. FatFs, libntfs and the partition readers all look for 55 AA there, so they are shown that,
 * and what is written to that sector keeps the drive's own mark: mounting a hidden drive never unhides it. */

/* A sector 0 just read: true (and the usual mark put back) if the drive is hidden. */
static inline bool stealth_read(u8 *s)
{
    if (s[510] != 0x55 || s[511] != 0xAB) return false;
    s[511] = 0xAA;
    return true;
}

/* A sector 0 about to be written to a hidden drive. True if it was changed: stealth_wrote() undoes it, as the
 * buffer is the caller's. */
static inline bool stealth_write(u8 *s)
{
    if (s[510] != 0x55 || s[511] != 0xAA) return false;
    s[511] = 0xAB;
    return true;
}

static inline void stealth_wrote(u8 *s)
{
    s[511] = 0xAA;
}

#endif
