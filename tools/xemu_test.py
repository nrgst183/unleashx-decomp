#!/usr/bin/env python3
"""Runs the dash in xemu through a test script and reports what happened.

  python tools/xemu_test.py [tests/xemu/basic.txt] [--hd] [--timeout 300]

It builds a test disc (the built default.xbe, assets/disc and the script as
uxtest/script.txt), then starts xemu with copies of your BIOS, EEPROM and
hard disk (from your xemu.toml), so your own drive is never written. The
dash follows the script (src/app/TestScript.cpp): presses buttons, launches
XBEs through the real launch path and goes on when it starts again, logging
to E:\\uxtest\\log.txt. While it runs, the debugger (xemu -s) watches the
dash's step and frame counters; if they stop moving, the dash's stack is
captured and the run counts as a hang. At the end the log is read straight
out of the disk image and the result printed (exit code 0 for a pass).

Options:
  --xbe PATH       the dash to test (default: the newest of build\\vs-rxdk
                   \\Release\\default.xbe and build\\rxdk\\default.xbe)
  --xemu PATH      xemu.exe (default: beside the MCPX ROM in xemu.toml)
  --config PATH    the xemu.toml with your BIOS, MCPX, EEPROM and disk
  --hd             720p: an HDTV AV pack and 480p/720p/widescreen allowed
  --1080i          as --hd, with 1080i allowed too (the dash picks it over 720p)
  --net            a network (xemu's NAT, through this PC's connection), the
                   FTP server at this PC's port 2122
  --mu             a blank, formatted memory unit in controller 1's slot A
  --show           leave xemu's window on the screen (by default it's moved
                   off it, and xemu is muted either way)
                   (its image is mu.bin in the work folder; fatx.py reads it)
  --add FILE       put FILE on the test disc, as D:\\uxtest\\<its name>, for
                   the script to read (repeatable)
  --timeout SEC    the whole run (300)
  --stall SEC      no progress for this long counts as a hang (40)
  --boot SEC       how long to leave it alone to boot first (25)
  --keep           keep the work folder (disk copy, logs, screenshots)
  --profile SEC    sample where the CPU is for that long, once the menu is up
  --profile-at SEC when to start sampling, after --boot (8)

Needs RXDK (llvm-nm, llvm-symbolizer and xdvdfs, from %RXDK%, by default
C:\\ProgramData\\RXDK) and Pillow for screenshots.
"""
import argparse
import ctypes
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import fatx  # noqa: E402

RXDK = os.environ.get('RXDK', r'C:\ProgramData\RXDK')
LLVM_BIN = os.path.join(RXDK, 'llvm', 'xbox-windows-x64', 'bin')


# ---- setup ---------------------------------------------------------------

def toml_paths(path):
    """The [sys.files] paths of an xemu.toml."""
    out = {}
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r"\s*(\w+_path)\s*=\s*'([^']*)'", line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


def eeprom_checksum(data):
    high = low = 0
    for (v,) in struct.iter_unpack('<I', data):
        total = (high << 32 | low) + v
        high, low = (total >> 32) & 0xFFFFFFFF, total & 0xFFFFFFFF
    return ~(high + low) & 0xFFFFFFFF


def eeprom_allow_hd(path, allow_1080i=False):
    e = bytearray(open(path, 'rb').read())
    if struct.unpack_from('<I', e, 0x60)[0] != eeprom_checksum(e[0x64:0xC0]):
        print('warning: the EEPROM user section checksum is unexpected; HD flags not set')
        return
    flags, = struct.unpack_from('<I', e, 0x94)
    flags |= 0x000B0000   # 480p, 720p, widescreen
    if allow_1080i:
        flags |= 0x00040000
    struct.pack_into('<I', e, 0x94, flags)
    struct.pack_into('<I', e, 0x60, eeprom_checksum(e[0x64:0xC0]))
    open(path, 'wb').write(e)


def make_memory_unit(path, size=8 * 1024 * 1024):
    """A blank memory unit image, formatted FATX as the Xbox does it: the
    superblock (2 KB clusters, the root directory in cluster 1), the FAT
    (FAT16) and an empty root directory."""
    cluster = 0x800
    clusters = size // cluster
    fat_bytes = (clusters * 2 + 0xFFF) & ~0xFFF
    image = bytearray(size)
    image[0:0x1000] = b'\xff' * 0x1000
    struct.pack_into('<4sIIIH', image, 0, b'FATX', 0x12345678, cluster // 512, 1, 0)
    struct.pack_into('<HH', image, 0x1000, 0xFFF8, 0xFFFF)   # media; the root directory's one cluster
    data = 0x1000 + fat_bytes
    image[data:data + cluster] = b'\xff' * cluster          # an empty directory
    with open(path, 'wb') as f:
        f.write(image)


def build_disc(work, xbe, script, extra=()):
    disc = os.path.join(work, 'disc')
    shutil.copytree(os.path.join(ROOT, 'assets', 'disc'), disc)
    shutil.copy(xbe, os.path.join(disc, 'default.xbe'))
    os.makedirs(os.path.join(disc, 'uxtest'))
    shutil.copy(script, os.path.join(disc, 'uxtest', 'script.txt'))
    # (Files the script reads, at D:\uxtest\<name>.)
    for path in extra:
        shutil.copy(path, os.path.join(disc, 'uxtest', os.path.basename(path)))
    iso = os.path.join(work, 'test.iso')
    xdvdfs = os.path.join(RXDK, 'tools', 'xdvdfs.exe')
    subprocess.run([xdvdfs, 'pack', disc, iso], check=True, stdout=subprocess.DEVNULL)
    return iso


def symbols(exe, names):
    out = subprocess.run([os.path.join(LLVM_BIN, 'llvm-nm.exe'), exe], capture_output=True, text=True).stdout
    found = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2].lstrip('_') in names:
            found[parts[2].lstrip('_')] = int(parts[0], 16)
    missing = [n for n in names if n not in found]
    if missing:
        sys.exit('%s has no %s: is it a build with TestScript.cpp?' % (exe, ', '.join(missing)))
    return found


def text_range(xbe):
    d = open(xbe, 'rb').read()
    base, = struct.unpack_from('<I', d, 0x104)
    headers, = struct.unpack_from('<I', d, 0x120)
    _, va, vs = struct.unpack_from('<III', d, headers - base)
    return va, va + vs


# ---- the debugger ------------------------------------------------------------

class Gdb:
    def __init__(self):
        self.s = socket.create_connection(('127.0.0.1', 1234), timeout=10)
        self.buf = b''

    def packet(self):
        while True:
            self.buf = self.buf.lstrip(b'+')
            start = self.buf.find(b'$')
            if start >= 0:
                end = self.buf.find(b'#', start)
                if end >= 0 and len(self.buf) - end >= 3:
                    data = self.buf[start + 1:end]
                    self.buf = self.buf[end + 3:]
                    self.s.sendall(b'+')
                    return data
            chunk = self.s.recv(65536)
            if not chunk:
                raise ConnectionError('the debugger went away')
            self.buf += chunk

    def cmd(self, data):
        self.s.sendall(b'$' + data + b'#' + ('%02x' % (sum(data) & 0xFF)).encode())
        return self.packet()

    def stop(self):
        # (xemu's stub doesn't always report the stop the interrupt causes:
        # ask why it stopped, and take that reply; a late report of the
        # interrupt is drained so it isn't taken for a later reply.)
        self.s.sendall(b'\x03')
        time.sleep(0.2)
        self.drain()
        self.cmd(b'?')
        self.drain()

    def drain(self):
        self.s.settimeout(0.3)
        try:
            while True:
                chunk = self.s.recv(65536)
                if not chunk:
                    break
        except (socket.timeout, TimeoutError):
            pass
        finally:
            self.s.settimeout(10)
        self.buf = b''

    def go(self):
        self.s.sendall(b'$c#63')

    def mem(self, addr, size):
        r = self.cmd(b'm%x,%x' % (addr, size))
        return None if not r or r.startswith(b'E') else bytes.fromhex(r.decode())

    def regs(self):
        return struct.unpack('<10I', bytes.fromhex(self.cmd(b'g').decode()[:80]))

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


class Debugger:
    """One connection to xemu's stub for the whole run (it serves one
    client; a connection left hanging blocks the next), made again if it
    breaks. Every stop is followed by a continue, even after an error, so
    the console is never left paused."""

    def __init__(self):
        self.g = None

    def paused(self, work):
        """work(gdb) with the CPU stopped; None if the stub doesn't answer."""
        try:
            if self.g is None:
                self.g = Gdb()
            self.g.stop()
        except (OSError, ConnectionError, ValueError):
            self.drop()
            return None
        try:
            return work(self.g)
        except (OSError, ConnectionError, ValueError):
            return None
        finally:
            try:
                self.g.go()
            except (OSError, AttributeError):
                self.drop()

    def drop(self):
        if self.g is not None:
            self.g.close()
        self.g = None


def read_counters(dbg, sym):
    """(line, heartbeat, result) from the running dash, or None."""
    def work(g):
        vals = []
        for name in ('g_nTestLine', 'g_dwTestHeartbeat', 'g_nTestResult'):
            m = g.mem(sym[name], 4)
            vals.append(struct.unpack('<i', m)[0] if m else None)
        return tuple(vals)
    return dbg.paused(work)


def capture_stack(dbg, exe, lo, hi):
    """The code addresses on the stack, symbolized: where the dash is."""
    def work(g):
        r = g.regs()
        words = []
        for off in range(0, 0x2000, 0x400):
            m = g.mem(r[4] + off, 0x400)
            if not m:
                break
            words += struct.unpack('<%dI' % (len(m) // 4), m)
        return r[8], r[4], words
    got = dbg.paused(work)
    if got is None:
        return ['(the debugger did not answer)']
    eip, esp, words = got
    crash = []
    # A bug check: the kernel spins polling the serial port (edx 0x3FD) with
    # interrupts off. The faults it stopped for show as trap frames on the
    # stack: eip, cs 8, eflags (bit 1 always set); say where they were.
    for i in range(1, len(words) - 2):
        if words[i] == 8 and words[i + 1] & 0x2 and not words[i + 1] & 0xFFFC0000:
            crash.append(words[i - 1])
    if crash:
        out = subprocess.run([os.path.join(LLVM_BIN, 'llvm-symbolizer.exe'), '--obj=' + exe, '--functions=linkage',
                              '--demangle'] + ['0x%x' % a for a in crash], capture_output=True, text=True).stdout
        names = out.strip().split('\n\n')
        crash_lines = ['interrupted at:']
        for a, s in zip(crash, names):
            where = s.replace('\n', '  ')[:200] if lo <= a < hi else '(kernel or library)'
            crash_lines.append('  %08x  %s' % (a, where))
    else:
        crash_lines = []
    addrs = [eip] if lo <= eip < hi else []
    for w in words:
        if lo <= w < hi and w not in addrs:
            addrs.append(w)
    addrs = addrs[:40]
    lines = ['eip=%08x esp=%08x%s' % (eip, esp, '' if lo <= eip < hi else ' (not in the dash: kernel or library)')]
    if addrs:
        out = subprocess.run([os.path.join(LLVM_BIN, 'llvm-symbolizer.exe'), '--obj=' + exe, '--functions=linkage',
                              '--demangle'] + ['0x%x' % a for a in addrs], capture_output=True, text=True).stdout
        for a, s in zip(addrs, out.strip().split('\n\n')):
            lines.append('  %08x  %s' % (a, s.replace('\n', '  ')[:200]))
    if crash_lines:
        lines.append('the console stopped with a bug check (a crash); the fault was')
        lines += crash_lines
    return lines


# ---- the window ---------------------------------------------------------------

def screenshot(pid, path):
    try:
        from PIL import Image
    except ImportError:
        return False
    import ctypes.wintypes as wt
    user32, gdi32 = ctypes.WinDLL('user32'), ctypes.WinDLL('gdi32')
    found = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def each(h, _):
        p = wt.DWORD()
        user32.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid and user32.IsWindowVisible(h):
            found.append(h)
        return True
    user32.EnumWindows(each, 0)
    if not found:
        return False
    hwnd = found[0]
    # Off the screen (keep_offscreen), the window draws nothing to capture:
    # brought back for a moment, under the other windows and without the
    # focus, then put back.
    outer = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(outer))
    away = outer.left <= -10000
    if away:
        user32.SetWindowPos(hwnd, 1, 0, 0, 0, 0, 0x1 | 0x10)   # HWND_BOTTOM, SWP_NOSIZE | SWP_NOACTIVATE
        time.sleep(0.6)
    try:
        r = wt.RECT()
        user32.GetClientRect(hwnd, ctypes.byref(r))
        w, h = r.right, r.bottom
        if w <= 0 or h <= 0:
            return False
        hdc = user32.GetDC(hwnd)
        mem = gdi32.CreateCompatibleDC(hdc)
        bmp = gdi32.CreateCompatibleBitmap(hdc, w, h)
        gdi32.SelectObject(mem, bmp)
        user32.PrintWindow(hwnd, mem, 3)
        header = struct.pack('<IiiHHIIiiII', 40, w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
        buf = ctypes.create_string_buffer(w * h * 4)
        gdi32.GetDIBits(mem, bmp, 0, h, buf, ctypes.create_string_buffer(header, 44), 0)
        Image.frombuffer('RGBA', (w, h), buf, 'raw', 'BGRA', 0, 1).convert('RGB').save(path)
        gdi32.DeleteObject(bmp)
        gdi32.DeleteDC(mem)
        user32.ReleaseDC(hwnd, hdc)
        return True
    finally:
        if away:
            user32.SetWindowPos(hwnd, 0, outer.left, outer.top, 0, 0, 0x1 | 0x4 | 0x10)


def keep_offscreen(proc, seconds=40):
    """Out of the way (xemu can't be minimized: that, or a resize, crashes it
    while a game runs): its window moved off the screen, at its own size,
    whenever it shows up on it during the first seconds (xemu places it
    again as it starts). (A screenshot brings it back for a moment.)"""
    import ctypes.wintypes as wt
    user32 = ctypes.WinDLL('user32')
    SWP_NOSIZE, SWP_NOZORDER, SWP_NOACTIVATE = 0x1, 0x4, 0x10
    end = time.time() + seconds
    while time.time() < end and proc.poll() is None:
        found = []

        @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
        def each(h, _):
            p = wt.DWORD()
            user32.GetWindowThreadProcessId(h, ctypes.byref(p))
            if p.value == proc.pid and user32.IsWindowVisible(h):
                found.append(h)
            return True
        user32.EnumWindows(each, 0)
        for hwnd in found:
            r = wt.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(r))
            if r.left > -10000:
                user32.SetWindowPos(hwnd, 0, -20000, -20000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)
        time.sleep(0.25)


# ---- the run -----------------------------------------------------------------------

def stable_xemu(xemu):
    """xemu.exe copied to one fixed folder without spaces (xemu can't run
    from a path with a space), reused while the source is unchanged. One
    place, so Windows' firewall asks about it once (--net), not on every
    run."""
    folder = os.path.join(os.environ.get('LOCALAPPDATA', tempfile.gettempdir()), 'uxtest_xemu')
    os.makedirs(folder, exist_ok=True)
    target = os.path.join(folder, 'xemu.exe')
    source = os.stat(xemu)
    if (not os.path.exists(target) or os.path.getsize(target) != source.st_size
            or int(os.path.getmtime(target)) != int(source.st_mtime)):
        try:
            shutil.copy2(xemu, target)
        except OSError:
            pass   # (in use by another run: that one is the same xemu)
    return target


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('script', nargs='?', default=os.path.join(ROOT, 'tests', 'xemu', 'basic.txt'))
    ap.add_argument('--xbe')
    ap.add_argument('--xemu')
    ap.add_argument('--show', action='store_true', help='leave the xemu window on the screen')
    ap.add_argument('--net', action='store_true', help="a network (xemu's NAT)")
    ap.add_argument('--config', default=os.path.join(os.environ.get('APPDATA', ''), 'xemu', 'xemu', 'xemu.toml'))
    ap.add_argument('--hd', action='store_true')
    ap.add_argument('--1080i', dest='hd1080', action='store_true')
    ap.add_argument('--mu', action='store_true')
    ap.add_argument('--add', action='append', default=[], metavar='FILE',
                    help='put FILE on the test disc, at D:\\uxtest\\<its name>')
    ap.add_argument('--timeout', type=int, default=300)
    ap.add_argument('--stall', type=int, default=40)
    ap.add_argument('--boot', type=int, default=25)
    ap.add_argument('--keep', action='store_true')
    ap.add_argument('--profile', type=int, default=0)
    ap.add_argument('--profile-at', dest='profile_at', type=float, default=8)
    args = ap.parse_args()

    candidates = [args.xbe] if args.xbe else [os.path.join(ROOT, 'build', 'vs-rxdk', 'Release', 'default.xbe'),
                                              os.path.join(ROOT, 'build', 'rxdk', 'default.xbe')]
    candidates = [c for c in candidates if c and os.path.exists(c)]
    if not candidates:
        sys.exit('no default.xbe: build the Xbox version first')
    xbe = max(candidates, key=os.path.getmtime)
    exe = os.path.join(os.path.dirname(xbe), 'default.exe')
    if not os.path.exists(exe):
        sys.exit('no %s beside the XBE (for the symbols)' % exe)
    sym = symbols(exe, ['g_nTestLine', 'g_dwTestHeartbeat', 'g_nTestResult'])
    lo, hi = text_range(xbe)

    paths = toml_paths(args.config)
    for key in ('bootrom_path', 'flashrom_path', 'eeprom_path', 'hdd_path'):
        if not os.path.exists(paths.get(key, '')):
            sys.exit('%s: no %s (set it up in xemu first, or pass --config)' % (args.config, key))
    xemu = args.xemu or os.path.join(os.path.dirname(paths['bootrom_path']), 'xemu.exe')
    if not os.path.exists(xemu):
        sys.exit('no xemu.exe at %s (pass --xemu)' % xemu)

    # A work folder without spaces: xemu splits its own path at them.
    work = tempfile.mkdtemp(prefix='uxtest_')
    print('work folder:', work)
    print('testing', xbe)
    try:
        iso = build_disc(work, xbe, args.script, args.add)
        files = {}
        for key, name in (('bootrom_path', 'mcpx.bin'), ('flashrom_path', 'bios.bin'),
                          ('eeprom_path', 'eeprom.bin'), ('hdd_path', 'hdd.qcow2')):
            files[key] = os.path.join(work, name)
            shutil.copy(paths[key], files[key])
        args.hd = args.hd or args.hd1080
        if args.hd:
            eeprom_allow_hd(files['eeprom_path'], args.hd1080)
        runner = stable_xemu(xemu)
        config = os.path.join(work, 'xemu.toml')
        with open(config, 'w') as f:
            f.write("[general]\nshow_welcome = false\n\n[display.ui]\naspect_ratio = 'native'\n\n"
                    "[net]\nenable = %s\n\n[sys]\nmem_limit = '64'\n%s\n[sys.files]\n"
                    % ('true' if args.net else 'false', "avpack = 'hdtv'\n" if args.hd else ''))
            for key, value in files.items():
                f.write("%s = '%s'\n" % (key, value))
            f.write("dvd_path = '%s'\n" % iso)
            if args.net:
                # (The FTP server: guest port 21 at host port 2122, for
                # tools/xemu_ftp.py --port 2122.)
                f.write("\n[net.nat]\nforward_ports = [ { host = 2122, guest = 21 } ]\n")
            if args.mu:
                mu = os.path.join(work, 'mu.bin')
                make_memory_unit(mu)
                f.write("\n[input.bindings]\nport1_driver = 'usb-xbox-gamepad'\nport1 = 'keyboard'\n\n"
                        "[input.peripherals.port1]\nperipheral_type_0 = 1\nperipheral_param_0 = '%s'\n" % mu)

        si = subprocess.STARTUPINFO()
        si.dwFlags = 1          # STARTF_USESHOWWINDOW
        si.wShowWindow = 4      # SW_SHOWNOACTIVATE (minimizing xemu crashes it)
        log = open(os.path.join(work, 'xemu.log'), 'w')
        # Muted: SDL's dummy audio driver.
        env = dict(os.environ, SDL_AUDIODRIVER='dummy')
        proc = subprocess.Popen([runner, '-config_path', config, '-dvd_path', iso, '-s'],
                                cwd=work, startupinfo=si, stdout=log, stderr=subprocess.STDOUT, env=env,
                                creationflags=0x00004000)   # BELOW_NORMAL: xemu is heavy
        if not args.show:
            threading.Thread(target=keep_offscreen, args=(proc,), daemon=True).start()
        args.profile_lines = None
        verdict, stack = watch(proc, sym, exe, lo, hi, args, work)
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        log.close()

        text = fatx.read_file(files['hdd_path'], 'E', '/uxtest/log.txt')
        print('\n---- E:\\uxtest\\log.txt' + ('' if text is not None else ' (none)'))
        if text:
            print(text.decode('latin-1').replace('\r\n', '\n').rstrip())
        if stack:
            print('\n---- where the dash was stuck')
            print('\n'.join(stack))
        if text and b'PASS' in text and verdict != 'hang':
            verdict = 'pass'
        if args.profile_lines:
            print('\n---- profile')
            print('\n'.join(args.profile_lines))
        print('\n==== %s' % verdict.upper())
        return 0 if verdict == 'pass' else 1
    finally:
        if args.keep:
            print('kept', work)
        else:
            shutil.rmtree(work, ignore_errors=True)


def watch(proc, sym, exe, lo, hi, args, work):
    """('pass' | 'fail' | 'hang' | 'timeout' | 'exited', the stack if stuck)."""
    start = time.time()
    last_progress = time.time()
    last = None
    dbg = Debugger()
    # (Not a touch until it has booted: a stop in the BIOS can hold the
    # console long enough to miss the disc.)
    time.sleep(args.boot)
    last_progress = time.time()
    try:
        return watching(proc, sym, exe, lo, hi, args, work, dbg, start, last_progress, last)
    finally:
        dbg.drop()


def profile(dbg, exe, seconds):
    """Where the CPU is, sampled for seconds: lines of 'share  function'.
    The XBE's code is named by its symbols (the libraries' too); the
    kernel's is lumped together. Also which of the dash's functions the
    library and kernel time was called from (the first return address into
    the XBE on the stack)."""
    here, called_from = {}, {}
    samples = 0
    end = time.time() + seconds

    def work(g):
        r = g.regs()
        stack = g.mem(r[4], 0x100) or b''
        callers = [w for w in struct.unpack('<%dI' % (len(stack) // 4), stack) if 0x11000 <= w < 0x800000]
        return r[8], callers[0] if callers else None
    while time.time() < end:
        got = dbg.paused(work)
        if got is None:
            time.sleep(0.5)
            continue
        eip, caller = got
        samples += 1
        here[eip] = here.get(eip, 0) + 1
        if (eip >= 0x80000000 or eip < 0x11000) and caller is not None:
            called_from[caller] = called_from.get(caller, 0) + 1
    if samples == 0:
        return ['(no samples)']
    addrs = [a for a in set(here) | set(called_from) if a < 0x80000000]
    names = {}
    if addrs:
        out = subprocess.run([os.path.join(LLVM_BIN, 'llvm-symbolizer.exe'), '--obj=' + exe, '--functions=linkage',
                              '--demangle'] + ['0x%x' % a for a in addrs], capture_output=True, text=True).stdout
        for a, s in zip(addrs, out.strip().split('\n\n')):
            names[a] = s.split('\n')[0][:110]

    def tally(counts):
        by = {}
        for a, n in counts.items():
            name = '(kernel)' if a >= 0x80000000 else names.get(a, '?')
            by[name] = by.get(name, 0) + n
        return sorted(by.items(), key=lambda kv: -kv[1])
    lines = ['%d samples over %d s' % (samples, seconds)]
    for name, n in tally(here)[:30]:
        lines.append('  %5.1f%%  %s' % (100.0 * n / samples, name))
    lines.append('kernel time, by the dash function it was called from:')
    for name, n in tally(called_from)[:12]:
        lines.append('  %5.1f%%  %s' % (100.0 * n / samples, name))
    return lines


def watching(proc, sym, exe, lo, hi, args, work, dbg, start, last_progress, last):
    if args.profile:
        time.sleep(args.profile_at)   # (by default the script's first wait: the menu up and idle)
        args.profile_lines = profile(dbg, exe, args.profile)
    while True:
        if proc.poll() is not None:
            return ('pass' if last and last[2] == 1 else 'exited'), None
        now = time.time()
        counters = read_counters(dbg, sym)
        if counters is not None:
            line, beat, result = counters
            if result == 1:
                try:
                    proc.wait(timeout=20)   # (it powers off)
                except subprocess.TimeoutExpired:
                    pass
                return 'pass', None
            if result == 2:
                return 'fail', None
            if counters != last:
                if last is None or line != last[0]:
                    print('  %5.0fs  line %s' % (now - start, line + 1 if line is not None and line >= 0 else '-'))
                last = counters
                last_progress = now
        if now - last_progress > args.stall:
            shot = os.path.join(work, 'hang.png')
            stack = capture_stack(dbg, exe, lo, hi)
            if screenshot(proc.pid, shot):
                stack.append('(screenshot: %s; run with --keep to keep it)' % shot)
            return 'hang', stack
        if now - start > args.timeout:
            return 'timeout', capture_stack(dbg, exe, lo, hi)
        time.sleep(3)


if __name__ == '__main__':
    sys.exit(main())
