#include <string.h>
#include <coreinit/time.h>
#include <mocha/fsa.h>

#include "rawguard.h"
#include "vfs.h"

#define SECTOR   512
#define CHECK_MS 1000       /* a swap takes longer than this */

static const char swapped_msg[] = "The card or drive was swapped. Remount drives first";

static u64 now_ms(void)
{
    return OSTicksToMilliseconds(OSGetSystemTime());
}

void rawguard_arm(RawGuard *g, FSAClientHandle client, int32_t handle, u32 sector, u8 *buf)
{
    g->swapped = false;
    g->armed = FSAEx_RawReadEx(client, buf, SECTOR, 1, sector, handle) >= 0;
    if (!g->armed)
        return;
    memcpy(g->id, buf, SECTOR);
    g->sector = sector;
    g->checked_ms = now_ms();
}

bool rawguard_ok(RawGuard *g, FSAClientHandle client, int32_t handle, u8 *buf)
{
    if (!g->swapped && (!g->armed || now_ms() - g->checked_ms < CHECK_MS))
        return true;
    if (!g->swapped) {
        g->checked_ms = now_ms();
        /* A failed read is no proof of a swap; the real request reports its own error. */
        if (FSAEx_RawReadEx(client, buf, SECTOR, 1, g->sector, handle) < 0 || !memcmp(buf, g->id, SECTOR))
            return true;
        g->swapped = true;
    }
    g_write_err = swapped_msg;
    return false;
}

/* The volume's own driver may rewrite that sector; that isn't a swap. */
void rawguard_wrote(RawGuard *g, const u8 *data, u32 first, u32 n)
{
    if (g->armed && g->sector >= first && g->sector - first < n)
        memcpy(g->id, data + (g->sector - first) * SECTOR, SECTOR);
}
