#!/usr/bin/env python
"""bounds_regress.py OUTDIR [pal.jp2]: regression files for two parser bounds fixes. Neither file
makes a fixed or unfixed reader touch memory outside the file; each shows whether the bound holds.

- psd-odd-block.psd (src/Engines/PSD/PSDEngine.c, copyLayerNames): a layer record whose last
  additional-information block has an odd length and ends exactly at the end of the record, then,
  outside the record, a 'luni' block naming the layer "LEAK". Padding the odd length used to step
  one byte past the record, after which the unsigned remaining length wrapped and the walk went on
  unbounded. Fixed: {8BIM}/LayerNames is ("A"), the record's own name; unfixed: ("LEAK").

- jp2-short-pclr.jp2 (src/Adapters/JP2/JP2Adapter.c, parseJP2Header): pal.jp2 (from the corpus)
  with a second pclr box that declares 16-bit columns but carries no entries. The box used to be
  rejected only after its depths had replaced the valid palette's, so the valid palette was read
  with the wrong stride. Fixed: decodes exactly as pal.jp2 does.

- jp2-narrow-palette.jp2 (src/Adapters/JP2/JP2Adapter.c, _cg_JP2GetPalette): pal.jp2 with its
  palette cut to one column (the first) in its sRGB colour space. ImageIO builds a 3-component
  indexed space and reads 3 bytes per entry, but the table had 1 byte per entry, so the colours
  came from the heap beyond it. Fixed: decodes exactly as jp2-narrow-palette-ref.jp2, whose palette
  has that column three times (grey).
"""
import os
import struct
import sys


def psd():
    record = b'\0' * 16 + struct.pack('>H', 0) + b'8BIMnorm' + struct.pack('>BBBB', 255, 0, 0, 0)
    extra = (struct.pack('>II', 0, 0) +              # no mask data, no blending ranges
             b'\x01A\0\0' +                          # Pascal name "A", padded to 4
             b'8BIMabcd' + struct.pack('>I', 1) + b'x')  # odd final block, no pad byte
    record += struct.pack('>I', len(extra)) + extra
    outside = (b'\0' + b'8BIMluni' + struct.pack('>II', 12, 4) +
               u'LEAK'.encode('utf-16-be'))
    info = struct.pack('>h', 2) + record + outside
    layers = struct.pack('>I', len(info)) + info
    header = b'8BPS' + struct.pack('>H', 1) + b'\0' * 6 + struct.pack('>HIIHH', 3, 1, 1, 8, 3)
    return (header + struct.pack('>I', 0) + struct.pack('>I', 0) +
            struct.pack('>I', len(layers)) + layers + struct.pack('>H', 0) + b'\x80\x40\x20')


def boxes(data, at, end):
    while at + 8 <= end:
        size, kind = struct.unpack('>I4s', data[at:at + 8])
        if size < 8 or at + size > end:
            raise ValueError('unexpected box layout')
        yield at, size, kind
        at += size


def jp2(path):
    data = open(path, 'rb').read()
    for at, size, kind in boxes(data, 0, len(data)):
        if kind == b'jp2h':
            short = struct.pack('>HB', 256, 3) + b'\x0f\x0f\x0f'
            short = struct.pack('>I', 8 + len(short)) + b'pclr' + short
            body = data[at + 8:at + size] + short
            return data[:at] + struct.pack('>I', 8 + len(body)) + b'jp2h' + body + data[at + size:]
    raise ValueError('no jp2h box')


def narrowPalette(path, copies):
    """pal.jp2 with each palette entry reduced to its first column, repeated `copies` times."""
    data = open(path, 'rb').read()
    for at, size, kind in boxes(data, 0, len(data)):
        if kind != b'jp2h':
            continue
        body = b''
        for b, bsize, bkind in boxes(data, at + 8, at + size):
            box = data[b:b + bsize]
            if bkind == b'pclr':
                entries, columns = struct.unpack('>HB', box[8:11])
                if columns != 3 or box[11:14] != b'\x07\x07\x07':
                    raise ValueError('expected an 8-bit, 3-column palette')
                table = box[14:14 + 3 * entries]
                pclr = struct.pack('>HB', entries, copies) + b'\x07' * copies
                pclr += b''.join(table[3 * e:3 * e + 1] * copies for e in range(entries))
                box = struct.pack('>I', 8 + len(pclr)) + b'pclr' + pclr
            elif bkind == b'cmap':
                if copies == 1:  # one component mapped through column 0
                    box = struct.pack('>I', 12) + b'cmap' + struct.pack('>HBB', 0, 1, 0)
            body += box
        return data[:at] + struct.pack('>I', 8 + len(body)) + b'jp2h' + body + data[at + size:]
    raise ValueError('no jp2h box')


def main():
    out = sys.argv[1]
    here = os.path.dirname(os.path.abspath(__file__))
    pal = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, '../../build/test/corpus/jp2/pal.jp2')
    if not os.path.isdir(out):
        os.makedirs(out)
    with open(os.path.join(out, 'psd-odd-block.psd'), 'wb') as f:
        f.write(psd())
    with open(os.path.join(out, 'jp2-short-pclr.jp2'), 'wb') as f:
        f.write(jp2(pal))
    with open(os.path.join(out, 'jp2-narrow-palette.jp2'), 'wb') as f:
        f.write(narrowPalette(pal, 1))
    with open(os.path.join(out, 'jp2-narrow-palette-ref.jp2'), 'wb') as f:
        f.write(narrowPalette(pal, 3))


if __name__ == '__main__':
    main()
