#ifndef MII3DS_H
#define MII3DS_H

#include <stdint.h>

#include "miikit/mii.h"

#define MII3DS_SIZE    0x60    /* Ver3StoreData, as the 3DS and Wii U keep a Mii */
#define MII3DS_QR_SIZE 0x70    /* nonce (8) + encrypted Mii (0x58) + tag (16) */

void mii_to_ver3(const mii *m, uint8_t out[MII3DS_SIZE]);
/* Sets the CRC at the end of a little-endian Ver3 record. */
void mii_ver3_crc(uint8_t v3[MII3DS_SIZE]);
/* What a 3DS / Wii U Mii QR code holds: from a Wii Mii, or from a little-endian Ver3 record as it is. */
void mii_qr_payload(const mii *m, uint8_t out[MII3DS_QR_SIZE]);
void mii_qr_payload_ver3(const uint8_t v3[MII3DS_SIZE], uint8_t out[MII3DS_QR_SIZE]);

#endif
