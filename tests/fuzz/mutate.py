#!/usr/bin/env python
"""mutate.py OUTDIR COUNT SEED FILE...
Writes COUNT mutants of the given seed files into OUTDIR, deterministically from SEED. Mutations:
random byte values, interesting values (0, 0xff, 0x7f, 0x80, 0xffffffff) over 1-4 bytes, chunk
duplication and deletion, and truncation. Each mutant keeps its seed's extension so that ImageIO's
extension hint matches the content's format."""
import os
import random
import sys

INTERESTING = [b'\x00', b'\xff', b'\x7f', b'\x80', b'\xff\xff', b'\x00\x00', b'\xff\xff\xff\xff', b'\x7f\xff\xff\xff',
               b'\x80\x00\x00\x00', b'\x00\x00\x00\x00']


def mutate(data, rng):
    data = bytearray(data)
    for _ in range(rng.randint(1, 6)):
        if len(data) < 8:
            break
        op = rng.random()
        k = rng.randrange(len(data))
        if op < 0.45:
            data[k] = rng.randrange(256)
        elif op < 0.75:
            value = rng.choice(INTERESTING)
            data[k:k + len(value)] = value
        elif op < 0.85:
            n = rng.randint(1, 64)
            data[k:k] = data[k:k + n]
        elif op < 0.93:
            del data[k:k + rng.randint(1, 64)]
        else:
            data = data[:max(k, 8)]
    return bytes(data)


def main():
    out, count, seed = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    seeds = [(path, open(path, 'rb').read()) for path in sys.argv[4:]]
    rng = random.Random(seed)
    if not os.path.isdir(out):
        os.makedirs(out)
    for i in range(count):
        path, data = rng.choice(seeds)
        extension = os.path.splitext(path)[1]
        with open(os.path.join(out, 'm%05d%s' % (i, extension)), 'wb') as f:
            f.write(mutate(data, rng))


if __name__ == '__main__':
    main()
