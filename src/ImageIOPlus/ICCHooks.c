/*
 * ImageIO-1052 imports each of these functions through a writable pointer section. Replacing the
 * three pointers confines this guard to profiles opened through ImageIO: other ColorSync clients
 * retain their normal ABI, while no attacker-controlled profile bytes reach ColorSync from an
 * image until ICCProfile.c has reconstructed them.
 */
#include "ICCHooks.h"
#include "../Common/ICCProfile.h"

#include <ApplicationServices/ApplicationServices.h>
#include <dlfcn.h>
#include <stdlib.h>

typedef ColorSyncProfileRef (*ColorSyncProfileCreateFunction)(CFDataRef, CFErrorRef *);
typedef CGColorSpaceRef (*ColorSpaceCreateWithICCProfileFunction)(CFDataRef);
typedef CGColorSpaceRef (*ColorSpaceCreateICCBasedFunction)(size_t, const CGFloat *,
                                                            CGDataProviderRef, CGColorSpaceRef);

static ColorSyncProfileCreateFunction gColorSyncProfileCreate;
static ColorSpaceCreateWithICCProfileFunction gColorSpaceCreateWithICCProfile;
static ColorSpaceCreateICCBasedFunction gColorSpaceCreateICCBased;

static CGColorSpaceRef standardSpace(IIOPlusICCColorSpace color, size_t components)
{
    CFStringRef name = NULL;
    if (color == IIOPlusICCGray || components == 1)
        name = kCGColorSpaceGenericGrayGamma2_2;
    else if (color == IIOPlusICCCMYK || components == 4)
        name = kCGColorSpaceGenericCMYK;
    else
        name = kCGColorSpaceSRGB;
    return CGColorSpaceCreateWithName(name);
}

static CFDataRef standardProfile(IIOPlusICCColorSpace color)
{
    CGColorSpaceRef space = standardSpace(color, 0);
    CFDataRef data = space ? CGColorSpaceCopyICCProfile(space) : NULL;
    if (space)
        CGColorSpaceRelease(space);
    return data;
}

/* A profile the rebuilder refuses is replaced with the standard profile of its colour model. When
 * not even the model can be read (a truncated or invalid header), nothing is returned: Apple's
 * constructors fail on such data too, and ImageIO then picks a space matching the image's own
 * channel count, where a substituted sRGB profile could disagree with it. */
static CFDataRef sanitizeOrStandard(CFDataRef data, IIOPlusICCColorSpace *color)
{
    char reason[192];
    CFDataRef clean = IIOPlusICCSanitize(data, color, reason, sizeof reason);
    if (!clean) {
        if (getenv("IIOPLUS_DEBUG"))
            IIOPlusLog("replaced malformed ICC profile: %s", reason[0] ? reason : "not CFData");
        if (*color == IIOPlusICCUnknown)
            return NULL;
        clean = standardProfile(*color);
    }
    return clean;
}

static ColorSyncProfileRef guardedColorSyncProfileCreate(CFDataRef data, CFErrorRef *error)
{
    IIOPlusICCColorSpace color = IIOPlusICCUnknown;
    CFDataRef clean = sanitizeOrStandard(data, &color);
    if (!clean)
        return NULL;
    ColorSyncProfileRef profile = gColorSyncProfileCreate(clean, error);
    CFRelease(clean);
    return profile;
}

static CGColorSpaceRef guardedColorSpaceCreateWithICCProfile(CFDataRef data)
{
    IIOPlusICCColorSpace color = IIOPlusICCUnknown;
    CFDataRef clean = sanitizeOrStandard(data, &color);
    CGColorSpaceRef space = clean ? gColorSpaceCreateWithICCProfile(clean) : NULL;
    if (clean)
        CFRelease(clean);
    if (!space && color != IIOPlusICCUnknown)
        space = standardSpace(color, 0);
    return space;
}

static CGColorSpaceRef guardedColorSpaceCreateICCBased(size_t components, const CGFloat *range,
                                                        CGDataProviderRef provider,
                                                        CGColorSpaceRef alternate)
{
    CFDataRef data = provider ? CGDataProviderCopyData(provider) : NULL;
    IIOPlusICCColorSpace color = IIOPlusICCUnknown;
    CFDataRef clean = sanitizeOrStandard(data, &color);
    if (data)
        CFRelease(data);
    CGDataProviderRef cleanProvider = clean ? CGDataProviderCreateWithCFData(clean) : NULL;
    if (clean)
        CFRelease(clean);
    CGColorSpaceRef space = cleanProvider ?
        gColorSpaceCreateICCBased(components, range, cleanProvider, alternate) : NULL;
    if (cleanProvider)
        CGDataProviderRelease(cleanProvider);
    if (!space)
        space = alternate ? CGColorSpaceRetain(alternate) : standardSpace(color, components);
    return space;
}

bool IIOPlusInstallICCHooks(IIOPlusImageIO *imageio)
{
    gColorSyncProfileCreate = (ColorSyncProfileCreateFunction)dlsym(RTLD_DEFAULT, "ColorSyncProfileCreate");
    gColorSpaceCreateWithICCProfile =
        (ColorSpaceCreateWithICCProfileFunction)dlsym(RTLD_DEFAULT, "CGColorSpaceCreateWithICCProfile");
    gColorSpaceCreateICCBased =
        (ColorSpaceCreateICCBasedFunction)dlsym(RTLD_DEFAULT, "CGColorSpaceCreateICCBased");
    if (!gColorSyncProfileCreate || !gColorSpaceCreateWithICCProfile || !gColorSpaceCreateICCBased) {
        IIOPlusLog("cannot resolve the original ICC constructors; ICC hooks are not installed");
        return false;
    }
    *imageio->colorSyncProfileCreateImport = (void *)guardedColorSyncProfileCreate;
    *imageio->colorSpaceCreateWithICCProfileImport = (void *)guardedColorSpaceCreateWithICCProfile;
    *imageio->colorSpaceCreateICCBasedImport = (void *)guardedColorSpaceCreateICCBased;
    return true;
}
