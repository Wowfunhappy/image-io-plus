#!/usr/bin/python -I
"""Dump ImageIO's CGImagePluginInfo records: each pointer slot resolved to a symbol or C string.
Usage: dump_plugins.py [x86_64|i386] [record-name-substring]"""
import struct, subprocess, sys, bisect

IMAGEIO = '/System/Library/Frameworks/ImageIO.framework/Versions/A/ImageIO'
arch = sys.argv[1] if len(sys.argv) > 1 else 'x86_64'
filt = sys.argv[2] if len(sys.argv) > 2 else ''
ptr = 8 if arch == 'x86_64' else 4
pfmt = '<Q' if ptr == 8 else '<I'

def run(*a):
    return subprocess.Popen(a, stdout=subprocess.PIPE).communicate()[0].decode('latin1')

# fat slice offset
data = open(IMAGEIO, 'rb').read()
nfat = struct.unpack('>I', data[4:8])[0]
want = 0x01000007 if arch == 'x86_64' else 7
for i in range(nfat):
    cpu, sub, off, size, al = struct.unpack('>5I', data[8 + 20 * i:28 + 20 * i])
    if cpu == want:
        base = off
mh = data[base:]
ncmds = struct.unpack('<I', mh[16:20])[0]
lc = 32 if ptr == 8 else 28
segs = []
for _ in range(ncmds):
    cmd, sz = struct.unpack('<II', mh[lc:lc + 8])
    if cmd in (0x19, 0x1):
        if cmd == 0x19:
            name, vmaddr, vmsize, fileoff, filesize = struct.unpack('<16sQQQQ', mh[lc + 8:lc + 56])
        else:
            name, vmaddr, vmsize, fileoff, filesize = struct.unpack('<16sIIII', mh[lc + 8:lc + 40])
        segs.append((vmaddr, vmsize, fileoff, filesize))
    lc += sz

def read(addr, n):
    for vm, vs, fo, fs in segs:
        if vm <= addr < vm + fs:
            return mh[fo + addr - vm:fo + addr - vm + n]
    return None

syms = []
for line in run('nm', '-arch', arch, '-n', IMAGEIO).splitlines():
    parts = line.split()
    if len(parts) == 3:
        syms.append((int(parts[0], 16), parts[2]))
addrs = [s[0] for s in syms]
binds = {}
for line in run('xcrun', 'dyldinfo', '-arch', arch, '-bind', IMAGEIO).splitlines():
    p = line.split()
    if len(p) >= 6 and p[0] == '__DATA':
        binds[int(p[2], 16)] = p[-1]

def sym(a):
    i = bisect.bisect_right(addrs, a) - 1
    if i >= 0:
        s, n = syms[i]
        return n if s == a else '%s+0x%x' % (n, a - s)
    return hex(a)

def cstr(a):
    b = read(a, 200)
    if b and b'\0' in b:
        s = b[:b.index(b'\0')]
        if s and all(32 <= c < 127 for c in bytearray(s)):
            return '"%s"' % s.decode()
    return None

def describe(a, slotaddr):
    if slotaddr in binds:
        return '-> ' + binds[slotaddr]
    if a == 0:
        return '0'
    s = cstr(a)
    if s:
        return s
    n = sym(a)
    if n.startswith('_cfstring') or 'cfstring' in n:
        b = read(a + 2 * ptr, ptr)
        if b:
            return 'CFSTR(%s)' % cstr(struct.unpack(pfmt, b)[0])
    return '%s (0x%x)' % (n, a)

names = [s for s in syms if s[1].startswith('_CGImagePluginInfo_') and filt in s[1]]
for a, n in names:
    i = addrs.index(a)
    end = addrs[i + 1] if i + 1 < len(addrs) else a + 14 * ptr
    print('%s @0x%x size 0x%x' % (n, a, end - a))
    for k in range(0, end - a, ptr):
        v = struct.unpack(pfmt, read(a + k, ptr))[0]
        print('  [%2d] +0x%02x 0x%016x %s' % (k // ptr, k, v, describe(v, a + k)))
