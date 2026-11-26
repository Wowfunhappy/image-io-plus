# Reference model of libRadiance __cg_RadReadRGBUInt16 tone mapping, decompiled
# from x86_64 disassembly (RangeCompression @0xd3d, doProcess @0x1219,
# gaussianBlur @0x821). Compares against ImageIO's actual output.
import sys, struct, math
import numpy as np
f32 = np.float32

def fmin(a, b):  # minss dst=a, src=b
    return a if a < b else b
def fmax(a, b):  # maxss dst=a, src=b
    return a if a > b else b

def blur(img, w, h, sigma):
    if float(sigma) <= 1e-5:
        return
    a = f32(math.exp(-5.994 / float(sigma)))
    b = f32(1.0) - a
    for it in range(9):
        for y in range(h):
            o = y * w
            prev = img[o]
            for i in range(w):
                prev = f32(prev * a) + f32(img[o + i] * b); img[o + i] = prev
            prev = img[o + w - 1]
            for i in range(w - 1, -1, -1):
                prev = f32(prev * a) + f32(img[o + i] * b); img[o + i] = prev
    for it in range(9):
        for x in range(w):
            prev = img[x]
            for j in range(h):
                k = j * w + x
                prev = f32(prev * a) + f32(img[k] * b); img[k] = prev
            prev = img[(h - 1) * w + x]
            for j in range(h - 1, -1, -1):
                k = j * w + x
                prev = f32(prev * a) + f32(img[k] * b); img[k] = prev

def doProcess(C, w, h, sigma, gamma, q1, q2):
    R, G, B = C
    N = w * h
    mins = [f32(10000)] * 3
    for i in range(N):
        for c in range(3):
            mins[c] = fmin(mins[c], C[c][i])
    if mins[0] < 0 or mins[1] < 0 or mins[2] < 0:
        m = fmin(mins[0], fmin(mins[1], mins[2]))
        for c in range(3):
            for i in range(N):
                C[c][i] = C[c][i] - m
    T = [f32(R[i] * f32(0.3)) + f32(G[i] * f32(0.6)) for i in range(N)]
    T = [f32(B[i] * f32(0.1)) + T[i] for i in range(N)]
    blur(T, w, h, sigma)
    for i in range(N):
        d = T[i] + f32(1.0)
        for c in range(3):
            C[c][i] = C[c][i] / d
    mn = [f32(10000)] * 3; mx = [f32(-10000)] * 3
    for i in range(N):
        for c in range(3):
            v = f32(np.power(C[c][i], gamma))
            C[c][i] = v
            mx[c] = fmax(mx[c], v); mn[c] = fmin(mn[c], v)
    lo_ = fmin(mn[0], fmin(mn[1], mn[2]))
    hi_ = fmax(mx[0], fmax(mx[1], mx[2]))
    rng = hi_ - lo_
    hist = [[f32(0)] * 256 for c in range(3)]
    for i in range(N):
        for c in range(3):
            t = (C[c][i] - lo_) / rng
            b = int(f32(f32(t * f32(255)) + f32(0.5)))
            hist[c][b] += f32(1)
    low = f32(0); high = f32(255)
    for i in range(256):
        if low == 0 and any(hist[c][i] > q1 for c in range(3)):
            low = f32(i)
        j = 255 - i
        if high == 255 and any(hist[c][j] > q2 for c in range(3)):
            high = f32(j)
    l = low / f32(255); hh = high / f32(255); d = hh - l
    for c in range(3):
        for i in range(N):
            r = (((C[c][i] - lo_) / rng) - l) / d
            dd = float(r) if f32(1.0) > r else 1.0
            C[c][i] = f32(dd) if dd > 0 else f32(0)

def tonemap(rgb, w, h):
    N = w * h
    ratio = f32(N) / f32(113472.0)
    s = abs(math.sqrt(float(ratio)))
    C1 = [[rgb[3 * i + c] for i in range(N)] for c in range(3)]
    C2 = [list(x) for x in C1]
    doProcess(C1, w, h, f32(40.0 * s), f32(0.3), f32(N * 0.002), f32(N * 0.001))
    M = [f32(1.0) if (C1[0][i] >= 1 or C1[1][i] >= 1 or C1[2][i] >= 1) else f32(0) for i in range(N)]
    blur(M, w, h, f32(s * 8.0))
    doProcess(C2, w, h, f32(s * 8.0), f32(0.3), f32(N * 0.0004), f32(N * 0.0002))
    out = []
    for i in range(N):
        m = M[i]
        for c in range(3):
            v = f32(float(C1[c][i]) * (1.0 - float(m)) + float(f32(C2[c][i] * m)))
            v = fmax(fmin(v, f32(1.0)), f32(0))
            out.append(v)
    return out

def to_u16(v):
    x = f32(float(v) * 65535.0 + 0.5)
    x = fmax(f32(0), x)
    return 65535 if x > f32(65535) else int(x)

if __name__ == '__main__':
    # args: floats.bin (raw float32 RGB from ImageIO float path) u16.bin w h
    fl = open(sys.argv[1], 'rb').read(); u = open(sys.argv[2], 'rb').read()
    w, h = int(sys.argv[3]), int(sys.argv[4])
    rgb = [f32(x) for x in struct.unpack('<%df' % (len(fl) // 4), fl)]
    ref = [to_u16(v) for v in tonemap(rgb, w, h)]
    got = struct.unpack('<%dH' % (len(u) // 2), u)
    diffs = [abs(a - b) for a, b in zip(ref, got)]
    print 'pixels', len(ref), 'max abs diff', max(diffs), 'exact', sum(1 for d in diffs if d == 0), 'first ref', ref[:6], 'got', got[:6]
