#!/usr/bin/env python
"""review_regress.py OUTDIR CORPUS: regression files for code-review fixes. CORPUS is the test
corpus directory (build/test/corpus); its WebP and JPEG XL files are wrapped.

- webp-anim-one-frame.webp (src/Engines/WebP/WebPEngine.c): an animation with one frame, smaller
  than its canvas and offset within it (webp/test.webp as an ANMF at (16,16) on a canvas 64 pixels
  larger). It went down the still-image path, which requires a frame the size of the canvas, and
  decoded blank. Fixed: the frame is composited onto a transparent canvas.

- webp-anim-no-alpha-flag.webp: the same without the VP8X ALPHA flag. The canvas outside the frame
  is still transparent, but the image was described as opaque and that border drew black. Fixed:
  the image has alpha whenever a frame does not cover the canvas.

- sgi-dimension1.sgi, sgi-dimension2.sgi (src/Engines/SGI/SGIEngine.c): DIMENSION 1 (one row) with
  YSIZE and ZSIZE 0, and DIMENSION 2 (one channel) with ZSIZE 0. The SGI format says those fields
  are ignored for such images; they were rejected. Fixed: 16x1 and 16x4 greyscale ramps.

- jxl-brob-exif.jxl (src/Engines/JXL/JXLEngine.c): jxl/grayscale.jxl in a container with its
  Exif (4043 bytes, mostly an ImageDescription) in a Brotli-compressed 'brob' box of 39 bytes.
  The Exif buffer was sized from the compressed length and the file failed to open. Fixed: it
  opens, with the same pixels as jxl/grayscale.jxl.

- gray-linear.icc, gray-linear.png, gray-alpha-linear.png: a linear grey profile (Generic Gray
  Profile with gamma 1.0) and grey ramps carrying it, without and with alpha. Saved as lossless JPEG
  XL (iiop-convert -q 1.0 gray-linear.png public.jpeg-xl gray-linear.jxl) the grey keeps its
  profile; the engine labelled such files sRGB, up to 73 levels off. Fixed: draws as the PNG does.
  tests/gen/jxl_gray.c writes the grey + alpha case from gray-linear.icc. Saved as WebP, the grey
  PNG used to carry its grey profile into an RGB file; it is now converted to sRGB and draws as
  the PNG does.

- hdr-long-header.hdr (src/Adapters/Radiance/RadianceAdapter.c): a 2x2 Radiance file whose header has
  a 127-character SOFTWARE= line before FORMAT= and a 254-character comment after it. Header lines
  were read in 127-byte pieces (as Apple's reader did), so the leftover newline ended the header
  early and the file failed to open. Fixed: it opens, 2x2.

The HEIF image-list fix (src/Engines/HEIF/HEIFEngine.c) is exercised by Nokia's C005.heic in the
corpus: its primary image is the thumbnail of its only top-level image.
"""
import os
import struct
import sys
import zlib


def chunk(kind, data):
    return kind + struct.pack('<I', len(data)) + data + (b'\0' if len(data) & 1 else b'')


def le24(value):
    return struct.pack('<I', value)[:3]


def webp(still, alphaFlag=True):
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
    flags = 0x12 if alphaFlag else 0x02  # ANIM | ALPHA, or ANIM alone
    vp8x = struct.pack('<B', flags) + b'\0\0\0' + le24(canvasW - 1) + le24(canvasH - 1)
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


def linearGray():
    """Generic Gray Profile with its kTRC set to gamma 1.0 (and its profile ID cleared)."""
    icc = bytearray(open('/System/Library/ColorSync/Profiles/Generic Gray Profile.icc', 'rb').read())
    for i in range(struct.unpack('>I', bytes(icc[128:132]))[0]):
        sig, off, size = struct.unpack('>4sII', bytes(icc[132 + 12 * i:144 + 12 * i]))
        if sig == b'kTRC':
            if bytes(icc[off:off + 4]) != b'curv' or struct.unpack('>I', bytes(icc[off + 8:off + 12]))[0] != 1:
                raise ValueError('expected a single-gamma kTRC')
            icc[off + 12:off + 14] = struct.pack('>H', 0x0100)
    icc[84:100] = b'\0' * 16
    return bytes(icc)


def grayPNG(icc, alpha):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    rows = []
    for y in range(64):
        row = bytearray(b'\0')
        for x in range(256):
            row += bytearray([x, (y * 4) & 0xff]) if alpha else bytearray([x])
        rows.append(bytes(row))
    header = struct.pack('>IIBBBBB', 256, 64, 8, 4 if alpha else 0, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'iCCP', b'linear gray\0\0' + zlib.compress(icc)) +
            chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))


def hdrLongHeader():
    header = (b'#?RADIANCE\n' + b'SOFTWARE=' + b'x' * 118 + b'\n' + b'FORMAT=32-bit_rle_rgbe\n' +
              b'# ' + b'y' * 252 + b'\n' + b'\n' + b'-Y 2 +X 2\n')
    pixels = b'\x80\x40\x20\x81' * 4  # flat RGBE
    return header + pixels


def main():
    out, corpus = sys.argv[1], sys.argv[2]
    if not os.path.isdir(out):
        os.makedirs(out)

    def write(name, data):
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)

    still = open(os.path.join(corpus, 'webp/test.webp'), 'rb').read()
    write('webp-anim-one-frame.webp', webp(still))
    write('webp-anim-no-alpha-flag.webp', webp(still, alphaFlag=False))
    write('sgi-dimension1.sgi', sgi(1, 16, 0, 0))
    write('sgi-dimension2.sgi', sgi(2, 16, 4, 0))
    write('hdr-long-header.hdr', hdrLongHeader())
    icc = linearGray()
    write('gray-linear.icc', icc)
    write('gray-linear.png', grayPNG(icc, False))
    write('gray-alpha-linear.png', grayPNG(icc, True))
    write('jxl-brob-exif.jxl', jxl(open(os.path.join(corpus, 'jxl/grayscale.jxl'), 'rb').read()))


if __name__ == '__main__':
    main()
