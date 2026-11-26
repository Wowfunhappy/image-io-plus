/* Prints ImageIO's source and destination type identifiers, one per line. */
#include <ApplicationServices/ApplicationServices.h>
#include <stdio.h>

static void print(const char *label, CFArrayRef types)
{
    for (CFIndex i = 0; i < CFArrayGetCount(types); i++) {
        char buffer[256];
        CFStringGetCString(CFArrayGetValueAtIndex(types, i), buffer, sizeof buffer, kCFStringEncodingUTF8);
        printf("%s %s\n", label, buffer);
    }
}

int main(void)
{
    CFArrayRef source = CGImageSourceCopyTypeIdentifiers();
    CFArrayRef destination = CGImageDestinationCopyTypeIdentifiers();
    print("source", source);
    print("destination", destination);
    return 0;
}
