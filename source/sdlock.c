#include <string.h>
#include <stdbool.h>
#include <mocha/mocha.h>
#include <mocha/fsa.h>

#include "sdlock.h"

/* MochaPayload 0.2.5's two FSA hooks build an unlocked client's capability mask from these words, with raw open of
 * the SD taken out (ios_fs main.c, DISABLED_CAPABILITIES). Any other build is left alone. */
static const uint32_t HOOK_AT[2] = { 0x107F832C, 0x107F84B0 };
static const uint32_t HOOK_WORDS[2][7] = {
    { 0xE3E02044, 0xE5C3201D, 0xE5C3201E, 0xE3E02040, 0xE3E01004, 0xE5C3201F, 0xE3A0A001 },
    { 0xE3E03044, 0xE5C0301D, 0xE5C0301E, 0xE3E03040, 0xE3E02004, 0xE5C0301F, 0xE3A0B001 },
};

/* The SD's mask byte gets 0xBF instead of 0xBB. In this order no state in between skips the hook's
 * "put the mask back" flag; undone in reverse. */
static const struct { uint32_t addr, orig, patched; } SD_PATCH[6] = {
    { 0x107F8334, 0xE5C3201E, 0xE3A0A001 },     /* strb r2,[r3,#30] -> mov sl,#1 */
    { 0x107F8330, 0xE5C3201D, 0xE5C3201E },     /* strb r2,[r3,#29] -> strb r2,[r3,#30] */
    { 0x107F8344, 0xE3A0A001, 0xE5C3201D },     /* mov sl,#1 -> strb r2,[r3,#29], r2 = 0xBF there */
    { 0x107F84B8, 0xE5C0301E, 0xE3A0B001 },
    { 0x107F84B4, 0xE5C0301D, 0xE5C0301E },
    { 0x107F84C8, 0xE3A0B001, 0xE5C0301D },
};

int sdlock_last = SDLOCK_PLAIN;

static bool hooks_known(void)
{
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 7; i++) {
            uint32_t v = 0;
            if (Mocha_IOSUKernelRead32(HOOK_AT[k] + i * 4, &v) != MOCHA_RESULT_SUCCESS || v != HOOK_WORDS[k][i])
                return false;
        }
    return true;
}

static bool lock_write(bool lift)
{
    for (int j = 0; j < 6; j++) {
        int i = lift ? j : 5 - j;
        if (Mocha_IOSUKernelWrite32(SD_PATCH[i].addr, lift ? SD_PATCH[i].patched : SD_PATCH[i].orig)
            != MOCHA_RESULT_SUCCESS && lift)
            return false;
    }
    return true;
}

FSError sdlock_raw_open(FSAClientHandle client, const char *dev, int32_t *handle)
{
    FSError rc = FSAEx_RawOpenEx(client, dev, handle);
    if (rc >= 0 || strcmp(dev, "/dev/sdcard01") != 0) {
        sdlock_last = SDLOCK_PLAIN;
        return rc;
    }
    if (!hooks_known()) {
        sdlock_last = SDLOCK_UNKNOWN_MOCHA;
        return rc;
    }
    /* Only the open is checked against the mask, so the handle keeps working once the lock is back. */
    if (lock_write(true))
        rc = FSAEx_RawOpenEx(client, dev, handle);
    lock_write(false);
    sdlock_last = rc >= 0 ? SDLOCK_LIFTED : SDLOCK_REFUSED;
    return rc;
}
