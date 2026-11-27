/* libImageIOPlus's view of the loaded ImageIO image. */
#ifndef IIOPLUS_HOST_H
#define IIOPLUS_HOST_H

#include "IIOPlusInternal.h"
#include <libkern/OSAtomic.h>
#include <pthread.h>

typedef struct IIOPluginInfo IIOPluginInfo;

/* ImageIO-1052 private state the registry touches. */
typedef struct IIOPlusImageIO {
    const struct mach_header *header;
    intptr_t slide;
    void (*buildPluginList)(void);
    pthread_once_t *buildPluginListOnce;
    size_t *pluginCount;
    IIOPluginInfo ***pluginList;
    OSSpinLock *pluginLock;
    void **dlsymImport;     /* ImageIO's bound pointer for dlsym */
    void **colorSyncProfileCreateImport;
    void **colorSpaceCreateWithICCProfileImport;
    void **colorSpaceCreateICCBasedImport;
} IIOPlusImageIO;

/* Locates ImageIO, checks it is a build whose layout the registry code was written against, and
 * resolves the private symbols. Returns false (after logging why) when anything does not match. */
bool IIOPlusHostAttach(IIOPlusImageIO *imageio, IIOPlusHost *host);

void IIOPlusLog(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif
