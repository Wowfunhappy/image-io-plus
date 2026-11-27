/* Strict ICC profile validation and reconstruction shared by ImageIOPlus and its engines. */
#ifndef IIOPLUS_ICC_PROFILE_H
#define IIOPLUS_ICC_PROFILE_H

#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>

typedef enum IIOPlusICCColorSpace {
    IIOPlusICCUnknown,
    IIOPlusICCGray,
    IIOPlusICCRGB,
    IIOPlusICCCMYK,
    IIOPlusICCLab,
    IIOPlusICCXYZ,
} IIOPlusICCColorSpace;

/* Returns a newly allocated, reconstructed profile or NULL. Unknown and nonessential tags are
 * discarded. `colorSpace` is filled from a readable header even when reconstruction fails. */
CFDataRef IIOPlusICCSanitize(CFDataRef profile, IIOPlusICCColorSpace *colorSpace,
                             char *reason, size_t reasonSize);

#endif
