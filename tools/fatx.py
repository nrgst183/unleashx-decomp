#!/usr/bin/env python3
"""Reads files out of an xemu hard disk image (qcow2 holding the Xbox's
FATX partitions), read-only. For tools/xemu_test.py, and by hand:

  python3 tools/fatx.py image.qcow2 ls E /uxtest
  python3 tools/fatx.py image.qcow2 get E /uxtest/log.txt log.txt
  python3 tools/fatx.py mu.bin ls MU /

The drive MU is a memory unit image (FATX from its first byte).

A raw image (not qcow2) works too.
"""
import os
import struct
import sys
import zlib

# The retail partitions: (offset, size) in bytes.
PARTITIONS = {'E': (0xABE80000, 0x1312D6000), 'C': (0x8CA80000, 0x1F400000), 'X': (0x00080000, 0x2EE00000),
              'Y': (0x2EE80000, 0x2EE00000), 'Z': (0x5DC80000, 0x2EE00000)}


class Raw:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.size = os.path.getsize(path)

    def read(self, pos, size):
        self.f.seek(pos)
        data = self.f.read(size)
        return data + bytes(size - len(data))


class Qcow2:
    def __init__(self, path):
        self.f = open(path, 'rb')
        h = self.f.read(48)
        magic, version, _, _, self.cluster_bits, self.size, _, l1_size, l1_off = struct.unpack('>IIQIIQIIQ', h)
        if magic != 0x514649FB:
            raise ValueError('not qcow2')
        self.cluster = 1 << self.cluster_bits
        self.f.seek(l1_off)
        self.l1 = struct.unpack('>%dQ' % l1_size, self.f.read(8 * l1_size))
        self.l2_entries = self.cluster // 8
        self.l2_cache = {}

    def _cluster(self, vcl):
        l1i, l2i = divmod(vcl, self.l2_entries)
        l2off = self.l1[l1i] & 0x00FFFFFFFFFFFE00 if l1i < len(self.l1) else 0
        if not l2off:
            return None
        l2 = self.l2_cache.get(l2off)
        if l2 is None:
            self.f.seek(l2off)
            l2 = struct.unpack('>%dQ' % self.l2_entries, self.f.read(self.cluster))
            self.l2_cache[l2off] = l2
        e = l2[l2i]
        if e & (1 << 62):   # compressed
            bits = 62 - (self.cluster_bits - 8)
            off = e & ((1 << bits) - 1)
            sectors = ((e >> bits) & ((1 << (self.cluster_bits - 8)) - 1)) + 1
            self.f.seek(off)
            return zlib.decompressobj(-12).decompress(self.f.read(sectors * 512))[:self.cluster]
        off = e & 0x00FFFFFFFFFFFE00
        if not off:
            return None
        self.f.seek(off)
        return self.f.read(self.cluster)

    def read(self, pos, size):
        out = bytearray()
        while size > 0:
            vcl, inner = divmod(pos, self.cluster)
            n = min(size, self.cluster - inner)
            c = self._cluster(vcl)
            out += c[inner:inner + n] if c else bytes(n)
            pos += n
            size -= n
        return bytes(out)


def open_image(path):
    with open(path, 'rb') as f:
        magic = f.read(4)
    return Qcow2(path) if magic == b'QFI\xfb' else Raw(path)


class Fatx:
    def __init__(self, disk, letter):
        self.d = disk
        if letter.upper() == 'MU':
            self.base, self.size = 0, disk.size
        else:
            self.base, self.size = PARTITIONS[letter.upper()]
        sb = disk.read(self.base, 0x1000)
        if sb[:4] != b'FATX':
            raise ValueError('no FATX file system on %s:' % letter)
        spc, self.root = struct.unpack_from('<II', sb, 8)
        self.cluster = spc * 512
        clusters = self.size // self.cluster
        self.fat32 = clusters >= 0xFFF0
        fat_bytes = (clusters * (4 if self.fat32 else 2) + 0xFFF) & ~0xFFF
        self.data_off = self.base + 0x1000 + fat_bytes
        self.fat = disk.read(self.base + 0x1000, fat_bytes)

    def next(self, c):
        if self.fat32:
            v, = struct.unpack_from('<I', self.fat, c * 4)
            return None if v >= 0xFFFFFFF0 else v
        v, = struct.unpack_from('<H', self.fat, c * 2)
        return None if v >= 0xFFF0 else v

    def read_chain(self, first, size=None):
        out = bytearray()
        c = first
        seen = 0
        while c and seen < 1 << 22:
            out += self.d.read(self.data_off + (c - 1) * self.cluster, self.cluster)
            if size is not None and len(out) >= size:
                break
            c = self.next(c)
            seen += 1
        return bytes(out[:size]) if size is not None else bytes(out)

    def entries(self, first):
        data = self.read_chain(first)
        for i in range(0, len(data), 64):
            n = data[i]
            if n in (0x00, 0xFF):
                break
            if n == 0xE5 or n > 42:
                continue
            first_c, size = struct.unpack_from('<II', data, i + 44)
            yield data[i + 2:i + 2 + n].decode('latin-1'), data[i + 1], first_c, size

    def find(self, path):
        """(name, attributes, first cluster, size), or None."""
        cur = self.root
        parts = [p for p in path.replace('\\', '/').split('/') if p]
        if not parts:
            return ('', 0x10, self.root, 0)
        for i, part in enumerate(parts):
            for name, attr, c, size in self.entries(cur):
                if name.lower() == part.lower():
                    if i == len(parts) - 1:
                        return name, attr, c, size
                    cur = c
                    break
            else:
                return None

    def read_file(self, path):
        found = self.find(path)
        if found is None or found[1] & 0x10:
            return None
        return self.read_chain(found[2], found[3])


def read_file(image, drive, path):
    """The file's bytes, or None (no such file, or no file system)."""
    try:
        return Fatx(open_image(image), drive).read_file(path)
    except ValueError:
        return None


def main():
    if len(sys.argv) < 5:
        sys.exit(__doc__)
    fs = Fatx(open_image(sys.argv[1]), sys.argv[3])
    if sys.argv[2] == 'ls':
        found = fs.find(sys.argv[4])
        if found is None:
            sys.exit('not found')
        for name, attr, first, size in fs.entries(found[2]):
            print('%s %10d  %s' % ('d' if attr & 0x10 else '-', size, name))
    else:
        data = fs.read_file(sys.argv[4])
        if data is None:
            sys.exit('not found')
        open(sys.argv[5], 'wb').write(data)
        print('wrote %s (%d bytes)' % (sys.argv[5], len(data)))


if __name__ == '__main__':
    main()
