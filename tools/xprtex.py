#!/usr/bin/env python3
"""Textures in an XPR1 bundle (CtlPanel.xpr, resource.xpr): list them,
save them as PNGs, and replace them with pictures.

  python tools/xprtex.py list <bundle.xpr>
  python tools/xprtex.py extract <bundle.xpr> <folder>
  python tools/xprtex.py replace <bundle.xpr> <out.xpr> <name>=<picture> ...

An XPR1 is a 12-byte header (magic, total size, header size), the
system-memory part (a tag table of {name offset, resource offset}, the
names, and 20-byte D3D resource headers), then the video-memory part (the
texels). A replaced texture keeps its name; its picture is scaled to fit
the size given (or the texture's own), and stored swizzled A8R8G8B8 with a
full mip chain off. Needs Pillow.
"""
import struct
import sys

from PIL import Image

XPR1 = 0x31525058

# D3D formats (the Xbox's): code -> (name, bytes per texel or None for DXT,
# swizzled)
FORMATS = {
    0x02: ('A1R5G5B5', 2, True), 0x03: ('X1R5G5B5', 2, True), 0x04: ('A4R4G4B4', 2, True),
    0x05: ('R5G6B5', 2, True), 0x06: ('A8R8G8B8', 4, True), 0x07: ('X8R8G8B8', 4, True),
    0x0C: ('DXT1', None, False), 0x0E: ('DXT3', None, False), 0x0F: ('DXT5', None, False),
    0x10: ('LIN_A1R5G5B5', 2, False), 0x11: ('LIN_R5G6B5', 2, False), 0x12: ('LIN_A8R8G8B8', 4, False),
    0x1D: ('LIN_A4R4G4B4', 2, False), 0x1E: ('LIN_X8R8G8B8', 4, False),
}


def swizzle_offsets(width, height):
    """Per-column and per-row parts of a swizzled (Morton) texel index: the
    bits of x and y interleaved, x lowest, the larger side's extra bits on
    top. Texel (x, y) is at table_x[x] | table_y[y]."""
    bw, bh = width.bit_length() - 1, height.bit_length() - 1
    table_x, table_y = [], []
    for x in range(width):
        rx, out_bit = 0, 0
        for k in range(max(bw, bh)):
            if k < bw:
                rx |= ((x >> k) & 1) << out_bit
                out_bit += 1
            if k < bh:
                out_bit += 1
        table_x.append(rx)
    for y in range(height):
        ry, out_bit = 0, 0
        for k in range(max(bw, bh)):
            if k < bw:
                out_bit += 1
            if k < bh:
                ry |= ((y >> k) & 1) << out_bit
                out_bit += 1
        table_y.append(ry)
    return table_x, table_y


class Bundle:
    def __init__(self, path):
        self.data = bytearray(open(path, 'rb').read())
        magic, total, header = struct.unpack_from('<III', self.data, 0)
        if magic != XPR1:
            raise SystemExit('%s: not an XPR1 bundle' % path)
        self.header_size = header
        self.sys = 12
        count = struct.unpack_from('<I', self.data, self.sys)[0]
        self.textures = []
        for i in range(count):
            name_at, res_at = struct.unpack_from('<II', self.data, self.sys + 4 + i * 8)
            end = self.data.index(0, self.sys + name_at)
            name = self.data[self.sys + name_at:end].decode('latin-1')
            self.textures.append((name, self.sys + res_at))

    def info(self, at):
        common, data, lock, fmt, size = struct.unpack_from('<5I', self.data, at)
        code = (fmt >> 8) & 0xFF
        levels = (fmt >> 16) & 0xF
        w = 1 << ((fmt >> 20) & 0xF)
        h = 1 << ((fmt >> 24) & 0xF)
        if size != 0:   # (a linear texture: its size is in Size)
            w = (size & 0xFFF) + 1
            h = ((size >> 12) & 0xFFF) + 1
        return {'common': common, 'data': data, 'format': fmt, 'code': code, 'levels': levels, 'w': w, 'h': h,
                'size': size}

    def image(self, at):
        t = self.info(at)
        name, bpp, swizzled = FORMATS.get(t['code'], ('?', None, False))
        w, h = t['w'], t['h']
        base = self.header_size + t['data']
        if bpp is None:
            return decode_dxt(self.data, base, w, h, t['code'])
        img = Image.new('RGBA', (w, h))
        px = img.load()
        tx, ty = swizzle_offsets(w, h) if swizzled else (None, None)
        for y in range(h):
            for x in range(w):
                i = (tx[x] | ty[y]) if swizzled else (y * w + x)
                o = base + i * bpp
                if bpp == 4:
                    b, g, r, a = self.data[o:o + 4]
                    if name in ('X8R8G8B8', 'LIN_X8R8G8B8'):
                        a = 255
                else:
                    v = self.data[o] | (self.data[o + 1] << 8)
                    if name.endswith('A4R4G4B4'):
                        a, r, g, b = ((v >> 12) & 15) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17
                    elif name.endswith('R5G6B5'):
                        r, g, b, a = ((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31, 255
                    else:
                        a = 255 if (v >> 15) or name.startswith('X') else 0
                        r, g, b = ((v >> 10) & 31) * 255 // 31, ((v >> 5) & 31) * 255 // 31, (v & 31) * 255 // 31
                px[x, y] = (r, g, b, a)
        return img


def decode_dxt(data, base, w, h, code):
    img = Image.new('RGBA', (w, h))
    px = img.load()
    block = 8 if code == 0x0C else 16
    o = base
    for by in range(0, h, 4):
        for bx in range(0, w, 4):
            alpha = [255] * 16
            if code == 0x0E:
                a64 = int.from_bytes(data[o:o + 8], 'little')
                alpha = [((a64 >> (4 * i)) & 15) * 17 for i in range(16)]
                c = o + 8
            elif code == 0x0F:
                a0, a1 = data[o], data[o + 1]
                bitsv = int.from_bytes(data[o + 2:o + 8], 'little')
                table = [a0, a1]
                if a0 > a1:
                    table += [((6 - i) * a0 + (i + 1) * a1) // 7 for i in range(6)]
                else:
                    table += [((4 - i) * a0 + (i + 1) * a1) // 5 for i in range(4)] + [0, 255]
                alpha = [table[(bitsv >> (3 * i)) & 7] for i in range(16)]
                c = o + 8
            else:
                c = o
            c0, c1, idx = struct.unpack_from('<HHI', data, c)

            def rgb(v):
                return ((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31
            p0, p1 = rgb(c0), rgb(c1)
            if c0 > c1 or code != 0x0C:
                cols = [p0, p1, tuple((2 * a + b) // 3 for a, b in zip(p0, p1)),
                        tuple((a + 2 * b) // 3 for a, b in zip(p0, p1))]
                transparent = -1
            else:
                cols = [p0, p1, tuple((a + b) // 2 for a, b in zip(p0, p1)), (0, 0, 0)]
                transparent = 3
            for i in range(16):
                k = (idx >> (2 * i)) & 3
                x, y = bx + i % 4, by + i // 4
                if x < w and y < h:
                    a = 0 if k == transparent else alpha[i]
                    px[x, y] = cols[k] + (a,)
            o += block
    return img


def cmd_list(path):
    b = Bundle(path)
    for name, at in b.textures:
        t = b.info(at)
        fname = FORMATS.get(t['code'], ('0x%02x' % t['code'],))[0]
        print('%-24s %4dx%-4d %-14s levels %d data +0x%x' % (name, t['w'], t['h'], fname, t['levels'], t['data']))


def cmd_extract(path, folder):
    import os
    os.makedirs(folder, exist_ok=True)
    b = Bundle(path)
    for name, at in b.textures:
        try:
            img = b.image(at)
        except Exception as e:   # (a format not decoded here)
            print('skipped', name, e)
            continue
        out = os.path.join(folder, name if name.lower().endswith('.png') else name + '.png')
        img.save(out)
        print(out, img.size)


def swizzle(img):
    w, h = img.size
    tx, ty = swizzle_offsets(w, h)
    out = bytearray(w * h * 4)
    px = img.load()
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            o = (tx[x] | ty[y]) * 4
            out[o:o + 4] = bytes((b, g, r, a))
    return bytes(out)


def fit(picture, w, h):
    """The picture scaled to fit w x h (kept in proportion), centered on a
    transparent w x h."""
    src = Image.open(picture).convert('RGBA')
    scale = min(w / src.width, h / src.height)
    sw, sh = max(1, round(src.width * scale)), max(1, round(src.height * scale))
    small = src.resize((sw, sh), Image.LANCZOS)
    canvas = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    canvas.paste(small, ((w - sw) // 2, (h - sh) // 2))
    return canvas


def cmd_replace(path, out, pairs):
    """Rebuild the bundle: the named textures from pictures (swizzled
    A8R8G8B8, one level), the rest as they were. Sizes stay the textures'
    own unless given as name=picture@WxH (powers of two)."""
    b = Bundle(path)
    wanted = {}
    for p in pairs:
        name, pic = p.split('=', 1)
        size = None
        if '@' in pic:
            pic, dims = pic.rsplit('@', 1)
            size = tuple(int(v) for v in dims.lower().split('x'))
        wanted[name.lower()] = (pic, size)
    unknown = set(wanted) - {n.lower() for n, _ in b.textures}
    if unknown:
        raise SystemExit('no such textures: %s' % ', '.join(sorted(unknown)))
    sysmem = bytearray(b.data[12:b.header_size])
    vid = bytearray()
    # Each texture's texels run to the next one's (or the end).
    starts = sorted(b.info(at)['data'] for _, at in b.textures)
    vid_size = len(b.data) - b.header_size
    for name, at in b.textures:
        t = b.info(at)
        # D3D texture data is 128-byte aligned.
        while len(vid) % 128:
            vid.append(0)
        offset = len(vid)
        r = at - 12
        if name.lower() not in wanted:
            # Kept as it is: its own bytes and format.
            later = [s for s in starts if s > t['data']]
            end = later[0] if later else vid_size
            vid += b.data[b.header_size + t['data']:b.header_size + end]
            struct.pack_into('<I', sysmem, r + 4, offset)
            continue
        pic, size = wanted[name.lower()]
        w, h = size or (t['w'], t['h'])
        for v in (w, h):
            if v & (v - 1):
                raise SystemExit('%s: %dx%d isn\'t a power of two' % (name, w, h))
        img = fit(pic, w, h)
        vid += swizzle(img)
        lw, lh = w.bit_length() - 1, h.bit_length() - 1
        fmt = t['format'] & 0x0000000F   # (keep the context/cube/dimension bits)
        fmt |= 0x20                     # 2 dimensions
        fmt |= 0x06 << 8                # A8R8G8B8, swizzled
        fmt |= 1 << 16                  # one level
        fmt |= (lw << 20) | (lh << 24)
        struct.pack_into('<I', sysmem, r + 4, offset)
        struct.pack_into('<I', sysmem, r + 12, fmt)
        struct.pack_into('<I', sysmem, r + 16, 0)
    header_size = 12 + len(sysmem)
    # (The video part starts on a 2048-byte boundary in the XDK's bundler.)
    pad = (-header_size) % 2048
    sysmem += bytes(pad)
    header_size += pad
    total = header_size + len(vid)
    data = struct.pack('<III', XPR1, total, header_size) + bytes(sysmem) + bytes(vid)
    open(out, 'wb').write(data)
    print('%s: %d bytes' % (out, total))


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    cmd = sys.argv[1]
    if cmd == 'list':
        cmd_list(sys.argv[2])
    elif cmd == 'extract':
        cmd_extract(sys.argv[2], sys.argv[3])
    elif cmd == 'replace':
        cmd_replace(sys.argv[2], sys.argv[3], sys.argv[4:])
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
