#!/usr/bin/env python
"""icc_cve.py OUTDIR: writes ICC profiles carrying the published ColorSync triggers, and 1x1 PNGs
embedding them (iCCP), for regression tests of the ICC rebuilder (src/Common/ICCProfile.c).

- CVE-2021-30942 (Project Zero 42451347): a curv inside an mAB curve set whose count makes
  ColorSync's 32-bit length (2 * count + 15) & ~3 wrap.
- CVE-2021-30917 (Project Zero 42451346): mAB/mBA with zero input channels, so ColorSync's CLUT
  interpolation uses an uninitialised index.

The rebuilder must refuse both (tests/tools/iiop-icc reports why), and ImageIO with ImageIO Plus
must decode the PNGs with the profile replaced by a standard one: the bytes never reach ColorSync.

It also writes a valid profile the rebuilder must accept:

- cmyk-mab-matrix.icc: a CMYK output profile whose A2B0 (mAB, 4 inputs, 3 outputs) and B2A0
  (mBA, 3 inputs, 4 outputs) use every element, matrix included. The matrix sits on the
  three-channel PCS side; the rebuilder once required three channels on both sides and replaced
  such profiles with Generic CMYK.
"""
import os
import struct
import sys
import zlib


def profile(tags, version=0x04200000, cls=b'mntr', space=b'RGB '):
    count = len(tags)
    offset = 128 + 4 + 12 * count
    table, body = b'', b''
    for signature, data in tags:
        while (offset + len(body)) % 4:
            body += b'\0'
        table += struct.pack('>4sII', signature, offset + len(body), len(data))
        body += data
    size = offset + len(body)
    header = (struct.pack('>I4sI4s4s4s', size, b'appl', version, cls, space, b'XYZ ') + b'\0' * 12 +
              b'acsp' + b'APPL' + b'\0' * 20 + struct.pack('>I', 0) + struct.pack('>iii', 63190, 65536, 54061) +
              b'\0' * 48)
    assert len(header) == 128
    return header + struct.pack('>I', count) + table + body


def xyz(x, y, z):
    return b'XYZ \0\0\0\0' + struct.pack('>iii', x, y, z)


DESC = b'desc\0\0\0\0' + struct.pack('>I', 5) + b'test\0' + b'\0' * (4 + 4 + 2 + 1 + 67)
LINEAR = b'curv\0\0\0\0' + struct.pack('>I', 0)
WRAPPING = b'curv\0\0\0\0' + struct.pack('>I', 0x7FFFFFF4) + b'\0' * 8


def mab(inputs, outputs, curves):
    """An mAB tag with only B curves (at offset 32)."""
    return b'mAB \0\0\0\0' + struct.pack('>BBBB', inputs, outputs, 0, 0) + struct.pack('>IIIII', 32, 0, 0, 0, 0) + curves


def lut_ab(reverse, inputs, outputs):
    """A complete mAB (or mBA when reverse) with B, matrix, M, CLUT and A elements."""
    pcs, device = (inputs, outputs) if reverse else (outputs, inputs)
    curves = lambda n: LINEAR * n
    one = 65536
    matrix = struct.pack('>12i', one, 0, 0, 0, one, 0, 0, 0, one, 0, 0, 0)
    grid = 2 ** inputs
    clut = struct.pack('16B', *([2] * inputs + [0] * (16 - inputs))) + b'\x01\0\0\0'
    clut += bytes(bytearray((i * 37) & 0xff for i in range(grid * outputs)))
    while len(clut) % 4:
        clut += b'\0'
    parts = [curves(pcs), matrix, curves(pcs), clut, curves(device)]  # B, matrix, M, CLUT, A
    offsets, body, at = [], b'', 32
    for part in parts:
        offsets.append(at)
        body += part
        at += len(part)
    kind = b'mBA ' if reverse else b'mAB '
    return kind + b'\0\0\0\0' + struct.pack('>BBBB', inputs, outputs, 0, 0) + struct.pack('>5I', *offsets) + body


def png(profile_bytes):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 1, 1, 8, 2, 0, 0, 0)) +
            chunk(b'iCCP', b'x\x00\x00' + zlib.compress(profile_bytes)) +
            chunk(b'IDAT', zlib.compress(b'\x00\x80\x40\x20')) + chunk(b'IEND', b''))


def main():
    out = sys.argv[1]
    if not os.path.isdir(out):
        os.makedirs(out)
    base = [(b'desc', DESC), (b'wtpt', xyz(63190, 65536, 54061))]
    cases = {
        'cve-2021-30942': base + [(b'A2B0', mab(3, 3, WRAPPING * 3)), (b'B2A0', mab(3, 3, LINEAR * 3))],
        'cve-2021-30917': base + [(b'A2B0', mab(0, 3, LINEAR * 3)), (b'B2A0', mab(3, 0, LINEAR * 3))],
    }
    valid = profile(base + [(b'A2B0', lut_ab(False, 4, 3)), (b'B2A0', lut_ab(True, 3, 4))],
                    cls=b'prtr', space=b'CMYK')
    with open(os.path.join(out, 'cmyk-mab-matrix.icc'), 'wb') as f:
        f.write(valid)
    for name, tags in sorted(cases.items()):
        data = profile(tags)
        with open(os.path.join(out, name + '.icc'), 'wb') as f:
            f.write(data)
        with open(os.path.join(out, name + '.png'), 'wb') as f:
            f.write(png(data))


if __name__ == '__main__':
    main()
