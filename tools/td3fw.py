#!/usr/bin/env python3
"""TD-3 firmware image tool: decode/encode Behringer TD-3 .syx update files.

The .syx format (from the jamtronix wiki, verified against 1.3.7 and rv0's flasher):
  F0 00 20 32 00 01 0A  0A  <len le7>  <sum le7>  00  'P0DTD\\0' 'TD-3\\0'  ver[3]  F7
  F0 00 20 32 00 01 0A  0B  <block# le7> 00 00  <512 bytes = 256 image bytes, nibble in bits 2..5> F7
Header bytes 17.. : NUL-terminated model + product strings, then 3 version bytes.
`sum` is the 28-bit sum of all image bytes (confirmed from rv0's flasher core.js).
"""
import sys, struct, hashlib

PREFIX = bytes([0xF0, 0x00, 0x20, 0x32, 0x00, 0x01, 0x0A])

def frames(u8):
    out, i = [], 0
    while True:
        s = u8.find(b'\xf0', i)
        if s < 0: return out
        e = u8.find(b'\xf7', s)
        if e < 0: raise ValueError('unterminated SysEx')
        out.append(u8[s:e+1]); i = e + 1

def le7(buf, o): return buf[o] | (buf[o+1] << 7) | (buf[o+2] << 14) | (buf[o+3] << 21)

def decode(u8):
    fr = frames(u8)
    if not fr or not all(f.startswith(PREFIX) for f in fr): raise ValueError('not a TD-3 SysEx file')
    hdr = [f for f in fr if f[7] == 0x0A]
    blocks = [f for f in fr if f[7] == 0x0B]
    others = [f for f in fr if f[7] not in (0x0A, 0x0B)]
    if len(hdr) != 1 or len(blocks) == 0: raise ValueError('not a TD-3 firmware update file')
    for i, f in enumerate(blocks):
        if (f[9] | (f[10] << 7)) != i: raise ValueError('frame %d out of order' % i)
    h = hdr[0]
    size, total = le7(h, 9), le7(h, 13)
    text = bytes(h[17:h.__len__()-4])
    name = text.split(b'\0')[0].decode('latin1')
    product = text.split(b'\0')[1].decode('latin1') if text.count(b'\0') >= 2 else ''
    version = '.'.join(str(b) for b in h[-4:-1])
    n = sum((len(f) - 14) // 2 for f in blocks)
    img = bytearray(n); p = 0; sm = 0
    for f in blocks:
        for i in range(13, len(f) - 1, 2):
            b = (((f[i] >> 2) & 15) << 4) | ((f[i+1] >> 2) & 15)
            img[p] = b; p += 1; sm += b
    if n != size: raise ValueError('size mismatch: header %d, data %d' % (size, n))
    if sm % (1 << 28) != total: raise ValueError('checksum mismatch')
    return bytes(img), dict(name=name, product=product, version=version, size=size, sum=total, sha256=hashlib.sha256(img).hexdigest())

def encode(template_syx, img, version=None, name='P0DTD', product='TD-3'):
    fr = frames(template_syx)
    hdr = [f for f in fr if f[7] == 0x0A][0]
    blocks = [f for f in fr if f[7] == 0x0B]
    per = (len(blocks[0]) - 14) // 2
    nfr = (len(img) + per - 1) // per
    sm = sum(img)
    nh = bytearray(hdr)
    for k in range(4):
        nh[9+k] = (len(img) >> (7*k)) & 0x7F
        nh[13+k] = (sm >> (7*k)) & 0x7F
    if version is None:
        version = tuple(hdr[-4:-1])
    elif isinstance(version, str):
        version = tuple(int(x) for x in version.split('.'))
    nh[-4] = version[0] & 0x7F; nh[-3] = version[1] & 0x7F; nh[-2] = version[2] & 0x7F
    # rebuild the NUL-terminated name/product area (header from byte 17 to before version+1)
    if name or product:
        txt = name.encode() + b'\0' + product.encode() + b'\0'
        # header has 3 trailing bytes: version[3] then F7. Pad text to the same length as template
        avail = len(hdr) - 17 - 4
        nh[17:17+avail] = txt.ljust(avail, b'\0')[:avail]
    lead = [f for f in fr if f[7] not in (0x0A, 0x0B)]
    out = [bytes(f) for f in lead] + [bytes(nh)]
    for k in range(nfr):
        n = min(per, len(img) - k * per)
        alt = blocks[k % (len(blocks) - 1)]
        tpl = blocks[k] if k < len(blocks) else alt
        g = bytearray(13 + 2*n + 1)
        g[:13] = tpl[:13]
        g[9] = k & 0x7F; g[10] = (k >> 7) & 0x7F
        for i in range(2*n):
            src = tpl[13+i] if 13+i < len(tpl)-1 else alt[13+i]
            g[13+i] = src
        for i in range(n):
            b = img[k*per+i]
            g[13+2*i] = (g[13+2*i] & 0x43) | (((b >> 4) & 15) << 2)
            g[14+2*i] = (g[14+2*i] & 0x43) | ((b & 15) << 2)
        g[-1] = 0xF7
        out.append(bytes(g))
    syx = b''.join(out)
    back, info = decode(syx)   # verify
    if back != bytes(img): raise ValueError('round-trip verify failed')
    return syx, info

def main():
    a = sys.argv[1:]
    if not a: print(__doc__); return 1
    if a[0] == 'info':
        img, info = decode(open(a[1], 'rb').read())
        print(info); return 0
    if a[0] == 'decode':
        img, info = decode(open(a[1], 'rb').read()); open(a[2], 'wb').write(img); print(info); return 0
    if a[0] == 'encode':
        tmpl = open(a[1], 'rb').read(); img = open(a[2], 'rb').read()
        ver = None; args = a[3:]
        if '--version' in args:
            i = args.index('--version'); ver = args[i+1]; del args[i:i+2]
        out = args[0]
        syx, info = encode(tmpl, img, version=ver)
        open(out, 'wb').write(syx); print(info); return 0
    print('unknown command', a[0]); return 1

if __name__ == '__main__':
    sys.exit(main())
