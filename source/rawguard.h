#ifndef RAWGUARD_H
#define RAWGUARD_H

#include <stdbool.h>
#include <coreinit/filesystem_fsa.h>
#include "gmu_types.h"

/* Spots a card or drive swapped without Remount, before the old mount writes onto it: the volume's first
 * sector (with its serial number) is read again now and then and compared. */
typedef struct {
    bool armed;
    bool swapped;
    u32 sector;
    u64 checked_ms;
    u8 id[512];
} RawGuard;

/* buf: one 64-byte-aligned sector. */
void rawguard_arm(RawGuard *g, FSAClientHandle client, int32_t handle, u32 sector, u8 *buf);
bool rawguard_ok(RawGuard *g, FSAClientHandle client, int32_t handle, u8 *buf);
void rawguard_wrote(RawGuard *g, const u8 *data, u32 first, u32 n);

#endif
