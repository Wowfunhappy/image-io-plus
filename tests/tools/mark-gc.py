#!/usr/bin/env python
"""mark-gc.py BINARY: sets the Objective-C image-info flags of every slice of BINARY to
"supports and requires garbage collection" (the flags -fobjc-gc-only produced; current compilers
refuse that option). Used to run iiop-gc as a garbage-collected application."""
import struct
import sys

SUPPORTS_GC, REQUIRES_GC = 1 << 1, 1 << 2


def patch_slice(data, base):
    magic = struct.unpack_from('<I', data, base)[0]
    if magic == 0xfeedfacf:
        header, segment_cmd, section_size, fmt = 32, 0x19, 80, '<16s16sQQIIIIIII'
    elif magic == 0xfeedface:
        header, segment_cmd, section_size, fmt = 28, 0x1, 68, '<16s16sIIIIIIIII'
    else:
        raise SystemExit('not a little-endian Mach-O slice at %#x' % base)
    ncmds = struct.unpack_from('<I', data, base + 16)[0]
    offset, patched = base + header, 0
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', data, offset)
        if cmd == segment_cmd:
            nsects = struct.unpack_from('<I', data, offset + (64 if magic == 0xfeedfacf else 48))[0]
            sect = offset + (72 if magic == 0xfeedfacf else 56)
            for _ in range(nsects):
                fields = struct.unpack_from(fmt, data, sect)
                name = fields[0].rstrip(b'\0')
                file_offset = fields[4]
                if name in (b'__objc_imageinfo', b'__image_info'):
                    flags_at = base + file_offset + 4
                    flags = struct.unpack_from('<I', data, flags_at)[0]
                    struct.pack_into('<I', data, flags_at, flags | SUPPORTS_GC | REQUIRES_GC)
                    patched += 1
                sect += section_size
        offset += size
    if not patched:
        raise SystemExit('no Objective-C image info in slice at %#x' % base)


def main():
    path = sys.argv[1]
    data = bytearray(open(path, 'rb').read())
    if struct.unpack_from('>I', data, 0)[0] == 0xcafebabe:
        count = struct.unpack_from('>I', data, 4)[0]
        for i in range(count):
            patch_slice(data, struct.unpack_from('>IIIII', data, 8 + 20 * i)[2])
    else:
        patch_slice(data, 0)
    open(path, 'wb').write(data)


if __name__ == '__main__':
    main()
