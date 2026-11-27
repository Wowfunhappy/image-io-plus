#!/usr/bin/env python
"""review_regress.py OUTDIR CORPUS: regression files for code-review fixes. CORPUS is the test
corpus directory (build/test/corpus); its WebP and JPEG XL files are wrapped.

- webp-anim-one-frame.webp (src/Engines/WebP/WebPEngine.c): an animation with one frame, smaller
  than its canvas and offset within it (webp/test.webp as an ANMF at (16,16) on a canvas 64 pixels
  larger). It went down the still-image path, which requires a frame the size of the canvas, and
  decoded blank. Fixed: the frame is composited onto a transparent canvas.

- sgi-dimension1.sgi, sgi-dimension2.sgi (src/Engines/SGI/SGIEngine.c): DIMENSION 1 (one row) with
  YSIZE and ZSIZE 0, and DIMENSION 2 (one channel) with ZSIZE 0. The SGI format says those fields
  are ignored for such images; they were rejected. Fixed: 16x1 and 16x4 greyscale ramps.

- jxl-brob-exif.jxl (src/Engines/JXL/JXLEngine.c): jxl/grayscale.jxl in a container with its
  Exif (4043 bytes, mostly an ImageDescription) in a Brotli-compressed 'brob' box of 39 bytes.
  The Exif buffer was sized from the compressed length and the file failed to open. Fixed: it
  opens, with the same pixels as jxl/grayscale.jxl.

The HEIF image-list fix (src/Engines/HEIF/HEIFEngine.c) is exercised by Nokia's C005.heic in the
corpus: its primary image is the thumbnail of its only top-level image.
"""
import os
import struct
import sys


def chunk(kind, data):
    return kind + struct.pack('<I', len(data)) + data + (b'\0' if len(data) & 1 else b'')


def le24(value):
    return struct.pack('<I', value)[:3]


def webp(still):
    if still[:4] != b'RIFF' or still[8:12] != b'WEBP' or still[12:16] not in (b'VP8 ', b'VP8L'):
        raise ValueError('expected a simple (VP8/VP8L) WebP')
    frame = still[12:]
    kind = still[12:16]
    payload = frame[8:8 + struct.unpack('<I', frame[4:8])[0]]
    if kind == b'VP8 ':
        width, height = struct.unpack('<HH', payload[6:10])
        width, height = width & 0x3fff, height & 0x3fff
    else:
        bits = struct.unpack('<I', payload[1:5])[0]
        width, height = (bits & 0x3fff) + 1, ((bits >> 14) & 0x3fff) + 1
    canvasW, canvasH = width + 64, height + 64
    vp8x = struct.pack('<B', 0x12) + b'\0\0\0' + le24(canvasW - 1) + le24(canvasH - 1)  # ANIM | ALPHA
    anim = struct.pack('<IH', 0, 0)  # transparent background, loop forever
    anmf = le24(16 // 2) + le24(16 // 2) + le24(width - 1) + le24(height - 1) + le24(100) + b'\x02'
    body = b'WEBP' + chunk(b'VP8X', vp8x) + chunk(b'ANIM', anim) + chunk(b'ANMF', anmf + chunk(kind, payload))
    return b'RIFF' + struct.pack('<I', len(body)) + body


def sgi(dimension, width, height, depth):
    header = struct.pack('>HBBHHHH', 474, 0, 1, dimension, width, height, depth)
    header += struct.pack('>II', 0, 255) + b'\0' * 4 + b'regression'.ljust(80, b'\0') + struct.pack('>I', 0)
    header = header.ljust(512, b'\0')
    rows = 1 if dimension == 1 else 4
    pixels = bytearray()
    for y in range(rows):
        for x in range(width):
            pixels.append((x * 16 + y * 64) & 0xff)
    return header + bytes(pixels)


# The Exif box contents (a 4-byte TIFF-header offset, then a little-endian TIFF with Orientation 1
# and a 4000-byte ImageDescription), compressed with brotli 1.2.1 (quality 11, window 22).
EXIF_BROTLI = bytearray.fromhex(u'1bca0ff885a8767b9f4435934090581808568a9c1808ccac030078efe82823e54f36569a20800b')


def box(kind, data):
    return struct.pack('>I', 8 + len(data)) + kind + data


def jxl(codestream):
    if codestream[:2] != b'\xff\x0a':
        raise ValueError('expected a bare JPEG XL codestream')
    return (box(b'JXL ', b'\r\n\x87\n') + box(b'ftyp', b'jxl \0\0\0\0jxl ') +
            box(b'brob', b'Exif' + bytes(EXIF_BROTLI)) + box(b'jxlc', codestream))


def main():
    out, corpus = sys.argv[1], sys.argv[2]
    if not os.path.isdir(out):
        os.makedirs(out)

    def write(name, data):
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)

    write('webp-anim-one-frame.webp', webp(open(os.path.join(corpus, 'webp/test.webp'), 'rb').read()))
    write('sgi-dimension1.sgi', sgi(1, 16, 0, 0))
    write('sgi-dimension2.sgi', sgi(2, 16, 4, 0))
    write('jxl-brob-exif.jxl', jxl(open(os.path.join(corpus, 'jxl/grayscale.jxl'), 'rb').read()))


if __name__ == '__main__':
    main()
