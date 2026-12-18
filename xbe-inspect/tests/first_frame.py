"""Build a standalone unsigned test XBE or verify XXCL's SDL readback."""
import argparse
import math
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import time

WIDTH, HEIGHT = 160, 120
PUSH = 0x10000
SURFACE = 0x100000


def landscape():
    """A sunset at a fire lookout, drawn entirely with NV097 clear rectangles."""
    rng = random.Random(47)
    for y, color in enumerate([0x15153B, 0x252052, 0x402964, 0x663777,
                               0x98427D, 0xCC5680, 0xF47777, 0xFFAB7B]):
        yield 0, y * 9, WIDTH, 9, color
    for _ in range(48):
        x, y = rng.randrange(WIDTH), rng.randrange(36)
        yield x, y, 1, 1, rng.choice([0xFFD9C3, 0xAE83BC])
    for dy in range(-16, 17):
        r = math.isqrt(16**2 - dy**2)
        yield 104 - r, 49 + dy, 2 * r + 1, 1, 0xFFE1A0 if dy < 5 else 0xFFC784
    for x, y, w in [(6, 41, 25), (20, 39, 7), (71, 46, 24), (117, 52, 36), (95, 57, 16)]:
        yield x, y, w, 1, 0xF88383
    for base, color, phase in [(62, 0x984372, 0), (70, 0x532E62, 4), (77, 0x2F2451, 6)]:
        for x in range(WIDTH):
            ridge = int(5 * math.sin(x / 11 + phase) + 3 * math.cos(x / 5))
            y = min(77, base + ridge - abs(x - 98) // 8 + rng.randrange(2))
            yield x, y, 1, 78 - y, color
    for y, color in enumerate([0xD96682, 0x99507E, 0x714480, 0x4B3467, 0x352954, 0x241D49]):
        yield 0, 78 + y * 7, WIDTH, 7, color
    for y in range(78, HEIGHT, 2):
        r = rng.randrange(4, 18)
        yield 104 - r + rng.randrange(-6, 6), y, 2 * r, 1, 0xFFAD80 if y < 91 else 0xDB6886
    dark = 0x10132F
    for x in range(WIDTH):
        y = min(HEIGHT, 80 + x // 3 if x < 105 else 90 + (WIDTH - x) // 2)
        if y < HEIGHT:
            yield x, y, 1, HEIGHT - y, dark
    for x, y, h in [(7, 86, 47), (18, 90, 32), (26, 92, 24), (65, 105, 29),
                    (74, 108, 21), (144, 102, 37), (155, 97, 53)]:
        yield x, y - h, 1, h, dark
        for i in range(1, h - 3, 2):
            r = i // 6 + (i % 6) // 2
            yield max(0, x - r), y - h + i, min(WIDTH, x + r + 1) - max(0, x - r), 2, dark
    for y in range(44, 98):
        dx = (y - 44) // 10
        yield 37 - dx, y, 2, 1, dark
        yield 49 + dx, y, 2, 1, dark
        for x in [38 + (y - 44) % 13, 50 - (y - 44) % 13]:
            yield x, y, 2, 1, dark
    yield 32, 43, 24, 3, dark
    yield 36, 34, 16, 10, dark
    for x in [38, 43, 48]:
        yield x, 36, 3, 5, 0xFFCB74
    for y in range(6):
        yield 43 - y * 2, 29 + y, 2 + y * 4, 1, dark
    yield 43, 20, 1, 10, dark
    yield 43, 20, 1, 1, 0xFF8063


def words(*values):
    return struct.pack(f"<{len(values)}I", *values)


def make_xbe(path):
    def packet(method, *data):
        return words(method | (len(data) << 18), *data)

    commands = bytearray(packet(0, 1) + packet(0x194, 2))
    commands += packet(0x200, WIDTH << 16, HEIGHT << 16, 0x128, WIDTH * 4, SURFACE)
    for x, y, w, h, color in landscape():
        commands += packet(0x1D98, x | ((x + w - 1) << 16), y | ((y + h - 1) << 16))
        commands += packet(0x1D90, 0xFF000000 | color, 0xF0)

    # The entry point writes RAMHT, DMA descriptors and USER registers itself.
    # No host helper or game-specific hooks participate in the submission.
    code = bytearray(b"\x56\x57\xfc")  # push esi, push edi, cld

    def store(address, value):
        code.extend(b"\xc7\x05" + words(address, value))  # mov [address], imm32

    for offset, value in [(8, 1), (12, 0x80010100), (16, 2), (20, 0x80000101),
                          (0x1000, 0x97), (0x1010, 0xB03D), (0x1014, 0x3FFFFFF),
                          (0x1020, 0xB002), (0x1024, 0x3FFFFFF)]:
        store(0xFD700000 + offset, value)
    code += b"\xbe" + words(0x12000) + b"\xbf" + words(0x80000000 + PUSH)
    code += b"\xb9" + words(len(commands) // 4) + b"\xf3\xa5"  # rep movsd
    store(0x80000000, PUSH | 1)  # DMA JUMP
    store(0xFD00322C, 0x102)
    store(0xFD002504, 1)
    store(0xFD003204, 0x100)
    store(0xFD800040, PUSH + len(commands))
    # Wait for USER.GET before returning to the SDL loop.
    code += b"\xf3\x90\x81\x3d" + words(0xFD800044, PUSH + len(commands)) + b"\x75\xf2"
    code += b"\x5f\x5e\x31\xc0\xc3"

    header = bytearray(4096)
    header[:4] = b"XBEH"
    size = 4096 + len(commands)
    struct.pack_into("<6I", header, 0x104, 0x10000, 4096, size + 4096, 0x178, 0, 0x10200)
    struct.pack_into("<4I", header, 0x11C, 1, 0x10400, 0, 0x11000 ^ 0xA8FC57AB)
    struct.pack_into("<I", header, 0x200, 464)
    title = "Night Watch".encode("utf-16le")
    header[0x20C:0x20C + len(title)] = title
    struct.pack_into("<6I", header, 0x400, 5, 0x11000, size, 4096, size, 0x10440)
    header[0x440:0x446] = b".text\0"
    path.write_bytes(header + code.ljust(4096, b"\x90") + commands)


def verify(executable):
    with tempfile.TemporaryDirectory(prefix="xxcl-frame-") as folder:
        root = Path(folder)
        guest, capture = root / "watch.xbe", root / "output.bmp"
        make_xbe(guest)
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", XXCL_CAPTURE_FRAME=str(capture))
        env.pop("XXCL_CAPTURE_FLIP", None)
        env.pop("XXCL_CAPTURE_DRAW", None)
        with subprocess.Popen([executable, guest, "--run", "--hdd-root", root / "hdd"], env=env) as process:
            try:
                deadline = time.monotonic() + 5
                while process.poll() is None and time.monotonic() < deadline:
                    if capture.exists() and capture.stat().st_size >= 54 + 640 * 480 * 3:
                        break
                    time.sleep(0.01)
                else:
                    raise RuntimeError("Guest did not reach SDL readback")
            finally:
                process.terminate()
                try:
                    process.wait(2)
                except subprocess.TimeoutExpired:
                    process.kill()
        bmp = capture.read_bytes()
        if bmp[:2] != b"BM" or struct.unpack_from("<iiHH", bmp, 18) != (640, 480, 1, 24):
            raise RuntimeError("expected a 640 by 480, 24-bit SDL capture")
        offset = struct.unpack_from("<I", bmp, 10)[0]
        expected = [[0] * WIDTH for _ in range(HEIGHT)]
        for x, y, w, h, color in landscape():
            for row in expected[y:y+h]:
                row[x:x+w] = [color] * w
        for y, row in enumerate(reversed(expected)):
            line = b"".join(color.to_bytes(3, "little") * 4 for color in row)
            if bmp[offset:offset + len(line) * 4] != line * 4:
                raise RuntimeError(f"SDL readback mismatch at guest row {HEIGHT - 1 - y}")
            offset += len(line) * 4


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    options = parser.add_mutually_exclusive_group(required=True)
    options.add_argument("--write", type=Path)
    options.add_argument("--verify", type=Path)
    args = parser.parse_args()
    if args.write:
        make_xbe(args.write)
    else:
        verify(args.verify)
