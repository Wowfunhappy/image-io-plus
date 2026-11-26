/*
 * iiop-threads FILE...
 * For each file: opens 20 image sources on it, decodes image 0 of each and keeps the sources
 * alive, then reports how many threads the process has. Decoders should not keep threads per
 * source; the count should stay near the baseline whatever the number of open sources.
 */
#include <ApplicationServices/ApplicationServices.h>
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned threadCount(void)
{
    thread_act_array_t threads;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS)
        return 0;
    for (mach_msg_type_number_t i = 0; i < count; i++)
        mach_port_deallocate(mach_task_self(), threads[i]);
    vm_deallocate(mach_task_self(), (vm_address_t)threads, count * sizeof *threads);
    return count;
}

int main(int argc, char **argv)
{
    enum { SOURCES = 20 };
    printf("baseline: %u threads\n", threadCount());
    for (int i = 1; i < argc; i++) {
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[i], (CFIndex)strlen(argv[i]), false);
        CGImageSourceRef sources[SOURCES];
        int decoded = 0;
        for (int k = 0; k < SOURCES; k++) {
            sources[k] = CGImageSourceCreateWithURL(url, NULL);
            CGImageRef image = sources[k] ? CGImageSourceCreateImageAtIndex(sources[k], 0, NULL) : NULL;
            if (image) {
                /* force the pixels */
                CFDataRef pixels = CGDataProviderCopyData(CGImageGetDataProvider(image));
                if (pixels) {
                    decoded++;
                    CFRelease(pixels);
                }
                CGImageRelease(image);
            }
        }
        usleep(300000); /* let transient workers exit */
        unsigned open = threadCount();
        for (int k = 0; k < SOURCES; k++)
            if (sources[k])
                CFRelease(sources[k]);
        usleep(300000);
        printf("%-40s decoded %2d/%d  threads with sources open %3u, after release %3u\n",
               strrchr(argv[i], '/') ? strrchr(argv[i], '/') + 1 : argv[i], decoded, SOURCES, open, threadCount());
        CFRelease(url);
    }
    return 0;
}
