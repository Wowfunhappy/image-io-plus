/* Bounded structural validation for DNG files before RawCamera sees them. */
#ifndef IIOPLUS_DNG_GUARD_H
#define IIOPLUS_DNG_GUARD_H

#include <stdbool.h>
#include <stddef.h>

typedef size_t (*IIOPlusDNGReadFunction)(void *context, void *buffer, size_t offset, size_t count);

/* Validates one complete classic-TIFF DNG through a random-access reader. On failure, `reason`
 * receives a short diagnostic when it is non-NULL and reasonSize is nonzero. */
bool IIOPlusValidateDNG(size_t fileSize, IIOPlusDNGReadFunction readFunction, void *context,
                        char *reason, size_t reasonSize);

#endif
