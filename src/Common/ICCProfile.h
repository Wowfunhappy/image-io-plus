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

/* The CoreGraphics name of the system colour space whose ICC profile is byte-identical to `profile`
 * (sRGB, Adobe RGB, the Generic spaces), or NULL. Such a profile is passed through unchanged. */
CFStringRef IIOPlusICCSystemProfileName(CFDataRef profile);

#endif
