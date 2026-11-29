/* Format signatures, in ImageIO's Identify calling convention. */
#ifndef IIOPLUS_IDENTIFY_H
#define IIOPLUS_IDENTIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool IIOPlusIdentifyWebP(const uint8_t *header, size_t length);
bool IIOPlusIdentifyJXL(const uint8_t *header, size_t length);
bool IIOPlusIdentifyAVIF(const uint8_t *header, size_t length);
bool IIOPlusIdentifyHEIF(const uint8_t *header, size_t length);
bool IIOPlusIdentifyHEIC(const uint8_t *header, size_t length);
bool IIOPlusIdentifySGI(const uint8_t *header, size_t length);
bool IIOPlusIdentifyMPO(const uint8_t *header, size_t length);
bool IIOPlusIdentifyPSD(const uint8_t *header, size_t length);
bool IIOPlusIdentifyQOI(const uint8_t *header, size_t length);

typedef enum IIOPlusISOBMFFKind {
    IIOPlusISOBMFFNone,
    IIOPlusISOBMFFAVIF,
    IIOPlusISOBMFFHEIC,
    IIOPlusISOBMFFHEIF,
} IIOPlusISOBMFFKind;

/* Classifies an ISO base media file by its leading ftyp box: AVIF and HEIC brands win over the
 * generic HEIF structural brands (mif1/msf1), and the major brand wins over compatible brands. */
IIOPlusISOBMFFKind IIOPlusClassifyISOBMFF(const uint8_t *header, size_t length);

#endif
