#!/usr/bin/python -I
"""Writes synthetic Radiance files covering the reader's paths into the directory given."""
import math, os, random, struct, sys

out = sys.argv[1]
random.seed(1234)

def rgbe(r, g, b):
    m = max(r, g, b)
    if m < 1e-32:
        return (0, 0, 0, 0)
    mant, e = math.frexp(m)
    s = mant * 256.0 / m
    return (int(r * s), int(g * s), int(b * s), e + 128)

def image(w, h, kind):
    px = []
    for y in range(h):
        for x in range(w):
            if kind == 'gradient':
                v = (x + 1) / float(w) * 4.0
                px.append((v, v * (y + 1) / float(h), 0.25))
            elif kind == 'spots':
                d = math.hypot(x - w * 0.3, y - h * 0.4)
                px.append((50.0 / (1 + d), 0.2 + 0.1 * math.sin(x * 0.3), 30.0 / (1 + abs(x - y))))
            else:
                px.append((random.random() * 8, random.random() * 2, random.random() * 0.5))
    return px

def rle_scanline(values):
    outb = b''
    i = 0
    n = len(values)
    while i < n:
        run = 1
        while i + run < n and run < 127 and values[i + run] == values[i]:
            run += 1
        if run >= 4:
            outb += struct.pack('BB', 128 + run, values[i]); i += run
        else:
            j = i
            lit = []
            while j < n and len(lit) < 128:
                r2 = 1
                while j + r2 < n and r2 < 4 and values[j + r2] == values[j]:
                    r2 += 1
                if r2 >= 4:
                    break
                lit.append(values[j]); j += 1
            outb += struct.pack('B', len(lit)) + bytes(bytearray(lit)); i = j
    return outb

def write(name, w, h, kind, rle=True, res=None, header=b'', fmt=b'FORMAT=32-bit_rle_rgbe\n', truncate=None, floatfmt=False):
    px = image(w, h, kind)
    data = b'#?RADIANCE\n' + header + (b'FORMAT=float\n' if floatfmt else fmt) + b'\n'
    data += (res or ('-Y %d +X %d' % (h, w)).encode()) + b'\n'
    if floatfmt:
        for p in px:
            data += struct.pack('<3f', *p)
    else:
        for y in range(h):
            row = [rgbe(*px[y * w + x]) for x in range(w)]
            if rle and 8 <= w < 0x8000:
                data += struct.pack('BBBB', 2, 2, w >> 8, w & 255)
                for c in range(4):
                    data += rle_scanline([p[c] for p in row])
            else:
                data += b''.join(struct.pack('BBBB', *p) for p in row)
    if truncate:
        data = data[:truncate]
    open(os.path.join(out, name), 'wb').write(data)

write('gradient-rle.hdr', 64, 32, 'gradient')
write('spots-rle.hdr', 120, 80, 'spots', header=b'EXPOSURE=2.0\nSOFTWARE=test\n')
write('random-flat.hdr', 40, 30, 'random', rle=False)
write('narrow-flat.hdr', 5, 9, 'random')
write('plusY.hdr', 32, 16, 'gradient', res=b'+Y 16 +X 32')
write('plusX.hdr', 16, 16, 'spots', res=b'+X 16 +Y 16')
write('float.hdr', 20, 10, 'spots', floatfmt=True)
write('truncated.hdr', 64, 32, 'gradient', truncate=400)
write('badsize.hdr', 64, 32, 'gradient', res=b'-Y 32 +X 65')
write('huge-claim.hdr', 8, 8, 'random', res=b'-Y 16384 +X 16384', truncate=300)
write('xyze.hdr', 8, 8, 'random', fmt=b'FORMAT=32-bit_rle_xyze\n')
