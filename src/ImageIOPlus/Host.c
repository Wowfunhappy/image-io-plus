/*
 * Finding ImageIO in memory and resolving the symbols libImageIOPlus and the engines use.
 *
 * ImageIO is not in the dyld shared cache on 10.9, so its mapped __LINKEDIT holds the complete
 * symbol table, local symbols included. Exported and local functions are both resolved from it;
 * libImageIOPlus does not link ImageIO, which loads it (through the codec adapters) before ImageIO
 * itself is initialized.
 */
#include "Host.h"

#include <asl.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uuid/uuid.h>

#define IMAGEIO_INSTALL_NAME "/System/Library/Frameworks/ImageIO.framework/Versions/A/ImageIO"

#if __LP64__
typedef struct mach_header_64 MachHeader;
typedef struct segment_command_64 SegmentCommand;
typedef struct section_64 Section;
typedef struct nlist_64 NList;
#define SEGMENT_COMMAND LC_SEGMENT_64
#else
typedef struct mach_header MachHeader;
typedef struct segment_command SegmentCommand;
typedef struct section Section;
typedef struct nlist NList;
#define SEGMENT_COMMAND LC_SEGMENT
#endif

void IIOPlusLog(const char *format, ...)
{
    char message[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof message, format, args);
    va_end(args);
    asl_log(NULL, NULL, ASL_LEVEL_NOTICE, "ImageIOPlus: %s", message);
    if (getenv("IIOPLUS_DEBUG"))
        fprintf(stderr, "ImageIOPlus: %s\n", message);
}

typedef struct LoadedImage {
    const MachHeader *header;
    intptr_t slide;
    const struct symtab_command *symtab;
    const struct dysymtab_command *dysymtab;
    uintptr_t linkeditBase;  /* address that corresponds to __LINKEDIT file offset 0 */
} LoadedImage;

static bool imageInstallName(const MachHeader *header, const char **name)
{
    const struct load_command *command = (const struct load_command *)(header + 1);
    for (uint32_t i = 0; i < header->ncmds; i++) {
        if (command->cmd == LC_ID_DYLIB) {
            const struct dylib_command *dylib = (const struct dylib_command *)command;
            *name = (const char *)command + dylib->dylib.name.offset;
            return true;
        }
        command = (const struct load_command *)((const char *)command + command->cmdsize);
    }
    return false;
}

static bool findImageIO(LoadedImage *image)
{
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const MachHeader *header = (const MachHeader *)_dyld_get_image_header(i);
        const char *name;
        if (header && imageInstallName(header, &name) && strcmp(name, IMAGEIO_INSTALL_NAME) == 0) {
            image->header = header;
            image->slide = _dyld_get_image_vmaddr_slide(i);
            return true;
        }
    }
    return false;
}

static bool parseImage(LoadedImage *image, char uuidString[37])
{
    const SegmentCommand *linkedit = NULL;
    const struct load_command *command = (const struct load_command *)(image->header + 1);
    uuidString[0] = '\0';
    for (uint32_t i = 0; i < image->header->ncmds; i++) {
        switch (command->cmd) {
        case SEGMENT_COMMAND: {
            const SegmentCommand *segment = (const SegmentCommand *)command;
            if (strncmp(segment->segname, SEG_LINKEDIT, sizeof segment->segname) == 0)
                linkedit = segment;
            break;
        }
        case LC_SYMTAB:
            image->symtab = (const struct symtab_command *)command;
            break;
        case LC_DYSYMTAB:
            image->dysymtab = (const struct dysymtab_command *)command;
            break;
        case LC_UUID:
            uuid_unparse_upper(((const struct uuid_command *)command)->uuid, uuidString);
            break;
        }
        command = (const struct load_command *)((const char *)command + command->cmdsize);
    }
    if (!linkedit || !image->symtab || !image->dysymtab)
        return false;
    image->linkeditBase = (uintptr_t)image->slide + linkedit->vmaddr - linkedit->fileoff;
    return true;
}

typedef struct SymbolRequest {
    const char *name;
    void **address;
} SymbolRequest;

/* Fills every request from ImageIO's symbol table; returns the number left unresolved. */
static size_t resolveSymbols(const LoadedImage *image, SymbolRequest *requests, size_t count)
{
    const NList *symbols = (const NList *)(image->linkeditBase + image->symtab->symoff);
    const char *strings = (const char *)(image->linkeditBase + image->symtab->stroff);
    size_t remaining = count;
    for (uint32_t i = 0; i < image->symtab->nsyms && remaining; i++) {
        const NList *symbol = &symbols[i];
        if ((symbol->n_type & N_STAB) || (symbol->n_type & N_TYPE) != N_SECT)
            continue;
        if (symbol->n_un.n_strx >= image->symtab->strsize)
            continue;
        const char *name = strings + symbol->n_un.n_strx;
        for (size_t r = 0; r < count; r++) {
            if (*requests[r].address == NULL && strcmp(name, requests[r].name) == 0) {
                *requests[r].address = (void *)(symbol->n_value + image->slide);
                remaining--;
            }
        }
    }
    for (size_t r = 0; r < count; r++)
        if (*requests[r].address == NULL)
            IIOPlusLog("ImageIO symbol %s not found", requests[r].name);
    return remaining;
}

/* The address of ImageIO's bound pointer for an imported symbol (lazy or non-lazy). */
static void **findImportSlot(const LoadedImage *image, const char *importName)
{
    const NList *symbols = (const NList *)(image->linkeditBase + image->symtab->symoff);
    const char *strings = (const char *)(image->linkeditBase + image->symtab->stroff);
    const uint32_t *indirect = (const uint32_t *)(image->linkeditBase + image->dysymtab->indirectsymoff);
    const struct load_command *command = (const struct load_command *)(image->header + 1);
    for (uint32_t i = 0; i < image->header->ncmds; i++) {
        if (command->cmd == SEGMENT_COMMAND) {
            const SegmentCommand *segment = (const SegmentCommand *)command;
            const Section *sections = (const Section *)(segment + 1);
            for (uint32_t s = 0; s < segment->nsects; s++) {
                const Section *section = &sections[s];
                uint32_t type = section->flags & SECTION_TYPE;
                if (type != S_LAZY_SYMBOL_POINTERS && type != S_NON_LAZY_SYMBOL_POINTERS)
                    continue;
                size_t entries = section->size / sizeof(void *);
                for (size_t e = 0; e < entries; e++) {
                    uint32_t index = section->reserved1 + (uint32_t)e;
                    if (index >= image->dysymtab->nindirectsyms)
                        break;
                    uint32_t symbolIndex = indirect[index];
                    if (symbolIndex & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS))
                        continue;
                    if (symbolIndex >= image->symtab->nsyms)
                        continue;
                    uint32_t strx = symbols[symbolIndex].n_un.n_strx;
                    if (strx < image->symtab->strsize && strcmp(strings + strx, importName) == 0)
                        return (void **)(section->addr + image->slide + e * sizeof(void *));
                }
            }
        }
        command = (const struct load_command *)((const char *)command + command->cmdsize);
    }
    return NULL;
}

static void hostLog(const char *format, ...)
{
    char message[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof message, format, args);
    va_end(args);
    IIOPlusLog("%s", message);
}

bool IIOPlusHostAttach(IIOPlusImageIO *imageio, IIOPlusHost *host)
{
    LoadedImage image = { 0 };
    char uuid[37];
    memset(imageio, 0, sizeof *imageio);
    memset(host, 0, sizeof *host);

    if (!findImageIO(&image)) {
        if (getenv("IIOPLUS_DEBUG"))
            fprintf(stderr, "ImageIOPlus: ImageIO is not loaded in this process\n");
        return false;
    }
    if (!parseImage(&image, uuid)) {
        IIOPlusLog("ImageIO's load commands are not as expected; new formats are not registered");
        return false;
    }
    /* The build is not checked: every symbol below is found by name, and Registry.c checks the
     * plug-in records' layout before changing anything. Mavericks' ImageIO builds share these
     * internals (docs/imageio-1052-internals.md, "Other ImageIO builds"); one that does not is
     * refused. */

    imageio->header = (const struct mach_header *)image.header;
    imageio->slide = image.slide;
    host->version = IIOPLUS_INTERFACE_VERSION;
    host->log = hostLog;

    SymbolRequest requests[] = {
        { "_BuildPluginList", (void **)&imageio->buildPluginList },
        { "_gBuildPluginListOnce", (void **)&imageio->buildPluginListOnce },
        { "_gPluginCount", (void **)&imageio->pluginCount },
        { "_gPluginList", (void **)&imageio->pluginList },
        { "_gPlugInLock", (void **)&imageio->pluginLock },
        { "_CGImagePluginGetOptions", (void **)&host->pluginGetOptions },
        { "_CGImagePluginGetProperties", (void **)&host->pluginGetProperties },
        { "_CGImagePluginGetMetadata", (void **)&host->pluginGetMetadata },
        { "_CGImagePluginGetSession", (void **)&host->pluginGetSession },
        { "_CGImagePluginSetImage", (void **)&host->pluginSetImage },
        { "_CGImageReadSessionGetSize", (void **)&host->readSessionGetSize },
        { "_CGImageReadSessionGetBytesAtOffset", (void **)&host->readSessionGetBytesAtOffset },
        { "_CGImageReadSessionIsFinal", (void **)&host->readSessionIsFinal },
        { "_CGImageReadSessionGetReadRef", (void **)&host->readSessionGetReadRef },
        { "_CGImageReadGetInfo", (void **)&host->readGetInfo },
        { "_CGImageReadSetInfo", (void **)&host->readSetInfo },
        { "_CGImagePlusSetGeometry", (void **)&host->pluginSetGeometry },
        { "_CGImageMetadataCreateFromLegacyProps", (void **)&host->metadataCreateFromProperties },
        { "_CGImageMetadataMerge", (void **)&host->metadataMerge },
        { "_CGImageSourceAddProperty", (void **)&host->sourceAddProperty },
        { "_CGImagePixelDataProviderGetSourceImage", (void **)&host->pixelDataProviderGetSourceImage },
        { "_CGImageWriteSessionPutBytes", (void **)&host->writeSessionPutBytes },
        { "_CGImagePluginInitJPEGAtOffset", (void **)&host->pluginInitJPEGAtOffset },
        { "_CreateMetadataFromXMPBuffer", (void **)&host->metadataFromXMPBuffer },
        { "_createMetadataFromDatabuffer", (void **)&host->metadataFromExifBuffer },
        { "_createMetadataFromIPTCDatabuffer", (void **)&host->metadataFromIPTCBuffer },
        { "_flagsFromImageSourceOptions", (void **)&host->flagsFromImageSourceOptions },
    };
    if (resolveSymbols(&image, requests, sizeof requests / sizeof requests[0]) != 0) {
        IIOPlusLog("ImageIO %s lacks symbols ImageIOPlus needs; new formats are not registered", uuid);
        return false;
    }
    imageio->dlsymImport = findImportSlot(&image, "_dlsym");
    imageio->colorSyncProfileCreateImport = findImportSlot(&image, "_ColorSyncProfileCreate");
    imageio->colorSpaceCreateWithICCProfileImport = findImportSlot(&image, "_CGColorSpaceCreateWithICCProfile");
    imageio->colorSpaceCreateICCBasedImport = findImportSlot(&image, "_CGColorSpaceCreateICCBased");
    if (!imageio->dlsymImport || !imageio->colorSyncProfileCreateImport ||
        !imageio->colorSpaceCreateWithICCProfileImport || !imageio->colorSpaceCreateICCBasedImport) {
        IIOPlusLog("ImageIO's required import slots were not found; protection and new formats are not installed");
        return false;
    }
    return true;
}
