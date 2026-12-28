/*
 * A USB CD / DVD drive, driven directly: Cafe OS's own USB storage driver only handles disks, so this finds a mass
 * storage interface (Bulk-Only Transport) whose INQUIRY says CD / DVD (peripheral type 5) through nsysuhs, takes it,
 * and sends it SCSI / MMC commands itself: READ TOC, READ CD, CD-TEXT, eject. Every command has a timeout, and a
 * failed transfer gets the BOT reset recovery (a class reset, then the endpoints' halts cleared).
 *
 * The same approach as the Wii CD player in quatric/vibribbon-wii (source/usbcd.c), over the Wii U's USB host.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <coreinit/cache.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <nsysuhs/uhs.h>

#include "usbcd.h"

#define ALIGN        0x40
#define MAX_PROFILES 8
#define MAX_XFER     0x10000
#define CBW_SIG      0x43425355u
#define CSW_SIG      0x53425355u

unsigned char usbcd_sense[3];
unsigned usbcd_got;

static UhsConfig *cfg;
static UhsHandle *uh;
static bool open_ok, have;
static uint32_t ifh; /* the interface we hold */
static uint8_t ifnum, ep_in, ep_out, cur_lun;
static uint32_t tag = 1;
static uint8_t *bounce; /* MAX_XFER, aligned */
static char name[48], why[96];

static void put32le(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}
static uint32_t get32le(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void lost(void *ctx, int32_t a, int32_t b)
{
    (void)ctx;
    (void)a;
    (void)b;
    have = false; /* unplugged, or taken back */
}

static int bulk(bool in, void *buf, uint32_t len, int timeout_ms)
{
    if (in)
        DCInvalidateRange(buf, (len + ALIGN - 1) & ~(ALIGN - 1));
    else
        DCFlushRange(buf, (len + ALIGN - 1) & ~(ALIGN - 1));
    int32_t r = (int32_t)UhsSubmitBulkRequest(
        uh, ifh, in ? ep_in : ep_out, in ? ENDPOINT_TRANSFER_IN : ENDPOINT_TRANSFER_OUT, buf, (int32_t)len, timeout_ms);
    if (in) DCInvalidateRange(buf, (len + ALIGN - 1) & ~(ALIGN - 1));
    return r;
}

/* BOT reset recovery: a Bulk-Only Mass Storage Reset, then both endpoints' halts cleared. */
static void recover(void)
{
    uint8_t *z = bounce;
    UhsSubmitControlRequest(uh, ifh, z, 0xFF, 0x21, 0, ifnum, 0, 2000);
    UhsClearEndpointHalt(uh, ifh, ep_in, ENDPOINT_TRANSFER_IN);
    UhsClearEndpointHalt(uh, ifh, ep_out, ENDPOINT_TRANSFER_OUT);
}

/* One command: CBW out, the data, CSW in. 0 done, 1 the drive said CHECK CONDITION, -1 the transfer failed. */
static int command(const uint8_t *cdb, uint8_t cl, void *data, uint32_t len, bool in, int timeout_ms)
{
    usbcd_got = 0;
    if (!have || len > MAX_XFER) return -1;
    uint8_t *b = bounce;
    memset(b, 0, ALIGN);
    put32le(b, CBW_SIG);
    put32le(b + 4, ++tag);
    put32le(b + 8, len);
    b[12] = in ? 0x80 : 0;
    b[13] = cur_lun;
    b[14] = cl;
    memcpy(b + 15, cdb, cl);
    if (bulk(false, b, 31, 2000) < 0) {
        recover();
        return -1;
    }
    uint32_t xgot = 0;
    if (len) {
        if (!in) memcpy(b, data, len);
        int32_t got = bulk(in, b, len, timeout_ms);
        if (got < 0) {
            /* a stall in the data phase: clear it and still read the CSW */
            UhsClearEndpointHalt(uh, ifh, in ? ep_in : ep_out, in ? ENDPOINT_TRANSFER_IN : ENDPOINT_TRANSFER_OUT);
        } else if (in) {
            uint32_t copy = (uint32_t)got < len ? (uint32_t)got : len;
            if (copy) memcpy(data, b, copy);
            if (copy < len) memset((uint8_t *)data + copy, 0, len - copy);
            xgot = copy;
        }
    }
    static uint8_t csw[ALIGN] __attribute__((aligned(ALIGN)));
    memset(csw, 0, sizeof(csw));
    if (bulk(true, csw, 13, 5000) < 0) {
        UhsClearEndpointHalt(uh, ifh, ep_in, ENDPOINT_TRANSFER_IN);
        if (bulk(true, csw, 13, 5000) < 0) {
            recover();
            return -1;
        }
    }
    if (get32le(csw) != CSW_SIG || get32le(csw + 4) != tag) {
        recover();
        return -1;
    }
    if (csw[12] == 0) {
        usbcd_got = xgot;
        return 0;
    }
    if (csw[12] == 1) return 1;
    recover(); /* phase error */
    return -1;
}

static void request_sense(void)
{
    static uint8_t s[18];
    uint8_t cdb[6] = {0x03, 0, 0, 0, 18, 0};
    memset(s, 0, sizeof(s));
    usbcd_sense[0] = usbcd_sense[1] = usbcd_sense[2] = 0;
    if (command(cdb, 6, s, 18, true, 3000) == 0) {
        usbcd_sense[0] = s[2] & 0x0F;
        usbcd_sense[1] = s[12];
        usbcd_sense[2] = s[13];
    }
}

bool usbcd_scsi(const unsigned char *cdb, unsigned char cl, void *data, unsigned len, bool in)
{
    int timeout = cdb[0] == 0xBE ? 20000 : cdb[0] == 0x1B ? 30000 : 10000; /* READ CD, START STOP UNIT */
    int r = command(cdb, cl, data, len, in, timeout);
    if (r == 1)
        request_sense();
    else if (r < 0)
        usbcd_sense[0] = usbcd_sense[1] = usbcd_sense[2] = 0xFF;
    return r == 0;
}

static bool take(UhsInterfaceProfile *p)
{
    ifh = p->if_handle;
    ifnum = p->if_desc.bInterfaceNumber;
    ep_in = ep_out = 0;
    uint32_t mask = 0;
    for (int i = 0; i < 16; i++) {
        UhsEndpointDescriptor *e = &p->in_endpoints[i];
        if (e->bLength && (e->bmAttributes & 3) == 2 && !ep_in) {
            ep_in = UHSEndpointGetNum(e);
            mask |= UHSEndpointGetMask(e);
        }
        e = &p->out_endpoints[i];
        if (e->bLength && (e->bmAttributes & 3) == 2 && !ep_out) {
            ep_out = UHSEndpointGetNum(e);
            mask |= UHSEndpointGetMask(e);
        }
    }
    if (!ep_in || !ep_out) {
        snprintf(why, sizeof(why), "A USB storage device has no bulk endpoints.");
        return false;
    }
    if (UhsAcquireInterface(uh, ifh, NULL, lost) != UHS_STATUS_OK) {
        snprintf(why, sizeof(why), "The system holds the USB storage device; GodModeU couldn't take it.");
        return false;
    }
    have = true;
    if (UhsAdministerEndpoint(uh, ifh, UHS_ADMIN_EP_ENABLE, mask, 4, MAX_XFER) != UHS_STATUS_OK) {
        snprintf(why, sizeof(why), "The USB drive's endpoints couldn't be enabled.");
        UhsReleaseInterface(uh, ifh, false);
        have = false;
        return false;
    }
    /* Query GET_MAX_LUN (single-LUN devices may stall it, so default to 0). */
    uint8_t *ml = bounce;
    memset(ml, 0, ALIGN);
    DCInvalidateRange(ml, ALIGN);
    int32_t max_lun = 0;
    if ((int32_t)UhsSubmitControlRequest(uh, ifh, ml, 0xFE, 0xA1, 0, ifnum, 1, 2000) >= 0) {
        DCInvalidateRange(ml, ALIGN);
        if (ml[0] <= 7) max_lun = ml[0];
    }

    uint8_t sub = p->if_desc.bInterfaceSubClass;
    bool answered = false;
    static uint8_t inq[36];
    static uint8_t gcfg[8];
    for (int lun = 0; lun <= max_lun; lun++) {
        cur_lun = (uint8_t)lun;
        uint8_t cdb[6] = {0x12, 0, 0, 0, 36, 0};
        bool ok = false;
        for (int t = 0; t < 3 && !ok; t++) {
            memset(inq, 0, sizeof(inq));
            ok = usbcd_scsi(cdb, 6, inq, 36, true) && usbcd_got >= 5;
            if (!ok && t < 2) {
                recover();
                OSSleepTicks(OSMillisecondsToTicks(300));
            }
        }
        if (!ok) continue;
        answered = true;
        bool is_odd = (inq[0] & 0x1F) == 5;
        if (!is_odd) {
            /* Some USB-to-ATAPI bridges report another type or need GET CONFIGURATION (0x46). */
            uint8_t gcdb[10] = {0x46, 0, 0, 0, 0, 0, 0, 0, 8, 0};
            memset(gcfg, 0, sizeof(gcfg));
            if ((usbcd_scsi(gcdb, 10, gcfg, 8, true) && usbcd_got >= 8) || sub == 0x02 || sub == 0x05) is_odd = true;
        }
        if (is_odd) {
            char v[9], m[17];
            memcpy(v, inq + 8, 8);
            v[8] = 0;
            memcpy(m, inq + 16, 16);
            m[16] = 0;
            for (int i = 7; i >= 0 && v[i] == ' '; i--)
                v[i] = 0;
            for (int i = 15; i >= 0 && m[i] == ' '; i--)
                m[i] = 0;
            snprintf(name, sizeof(name), "%s %s", v, m);
            return true;
        }
    }
    snprintf(why, sizeof(why),
             answered ? "The USB storage device isn't a CD / DVD drive."
                      : "A USB storage device didn't answer INQUIRY.");
    cur_lun = 0;
    UhsReleaseInterface(uh, ifh, false);
    have = false;
    return false;
}

bool usbcd_find(void)
{
    if (have) return true;
    snprintf(why, sizeof(why), "No USB CD / DVD drive is plugged in.");
    if (!bounce && !(bounce = memalign(ALIGN, MAX_XFER))) return false;
    if (!open_ok) {
        cfg = memalign(ALIGN, sizeof(*cfg));
        uh = memalign(ALIGN, sizeof(*uh));
        void *buf = memalign(ALIGN, UHS_CONFIG_BUFFER_SIZE);
        if (!cfg || !uh || !buf) {
            free(cfg);
            free(uh);
            free(buf);
            cfg = NULL;
            uh = NULL;
            return false;
        }
        memset(cfg, 0, sizeof(*cfg));
        memset(uh, 0, sizeof(*uh));
        cfg->controller_num = 0;
        cfg->buffer = buf;
        cfg->buffer_size = UHS_CONFIG_BUFFER_SIZE;
        if (UhsClientOpen(uh, cfg) != UHS_STATUS_OK) {
            snprintf(why, sizeof(why), "The USB host (UHS) couldn't be opened.");
            free(buf);
            free(cfg);
            free(uh);
            cfg = NULL;
            uh = NULL;
            return false;
        }
        open_ok = true;
    }
    UhsInterfaceFilter *f = memalign(ALIGN, ALIGN);
    UhsInterfaceProfile *p = memalign(ALIGN, sizeof(UhsInterfaceProfile) * MAX_PROFILES);
    bool found = false;
    if (f && p) {
        memset(f, 0, ALIGN);
        f->match_params = MATCH_IF_CLASS;
        f->if_class = 8; /* mass storage */
        memset(p, 0, sizeof(UhsInterfaceProfile) * MAX_PROFILES);
        int32_t n = (int32_t)UhsQueryInterfaces(uh, f, p, MAX_PROFILES);
        for (int32_t i = 0; i < n && i < MAX_PROFILES && !found; i++)
            if (p[i].if_desc.bInterfaceProtocol == 0x50) found = take(&p[i]); /* Bulk-Only */
    }
    free(f);
    free(p);
    return found;
}

void usbcd_close(void)
{
    if (have) UhsReleaseInterface(uh, ifh, false);
    have = false;
    if (open_ok) {
        UhsClientClose(uh);
        free(cfg->buffer);
        free(cfg);
        free(uh);
        cfg = NULL;
        uh = NULL;
        open_ok = false;
    }
    free(bounce);
    bounce = NULL;
}

bool usbcd_present(void)
{
    return have;
}
const char *usbcd_name(void)
{
    return name;
}
const char *usbcd_why(void)
{
    return why;
}

bool usbcd_eject(void)
{
    uint8_t ra[6] = {0x1E, 0, 0, 0, 0, 0}; /* allow removal, then START STOP UNIT with LoEj */
    uint8_t ej[6] = {0x1B, 0, 0, 0, 0x02, 0};
    if (!have) return false;
    usbcd_scsi(ra, 6, NULL, 0, false);
    return usbcd_scsi(ej, 6, NULL, 0, false);
}
