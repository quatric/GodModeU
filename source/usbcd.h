/*
 * A USB CD / DVD drive through nsysuhs (Cafe OS's own USB storage driver only handles disks): SCSI / MMC commands
 * over Bulk-Only Transport. One drive at a time.
 */
#ifndef USBCD_H
#define USBCD_H

#include <stdbool.h>

bool usbcd_find(void);  /* looks for a drive and takes it; true if there is one */
void usbcd_close(void); /* gives it back (Remount, exit) */
bool usbcd_present(void);
const char *usbcd_name(void); /* "HL-DT-ST DVDRAM GP60NS50" */
const char *usbcd_why(void);  /* why usbcd_find found none */
/* One command; true when the drive reports success. On failure usbcd_sense holds the sense key, ASC and ASCQ
 * (FF FF FF: the transfer itself failed). */
bool usbcd_scsi(const unsigned char *cdb, unsigned char cl, void *data, unsigned len, bool in);
extern unsigned char usbcd_sense[3];
extern unsigned usbcd_got; /* bytes actually returned by the last IN command */
bool usbcd_eject(void);

#endif
