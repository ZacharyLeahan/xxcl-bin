"""Exercise the XBE parser and the native import table with an original guest."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def fixture(debug=False):
    data = bytearray(8192)
    data[:4] = b"XBEH"
    struct.pack_into("<4I", data, 0x104, 0x10000, 0x1000, 0x2000, 0x178)
    key = 0x94859D4B if debug else 0xA8FC57AB
    struct.pack_into("<4I", data, 0x11C, 1, 0x10400, 0, 0x11000 ^ key)
    key = 0xEFB1F152 if debug else 0x5B6D40B6
    struct.pack_into("<I", data, 0x158, 0x11200 ^ key)
    # A library table may also begin with an ordinal-like value.
    struct.pack_into("<I", data, 0x164, 0x11100)
    struct.pack_into("<I", data, 0x1100, 0x80000001)
    struct.pack_into("<6I", data, 0x400, 5, 0x11000, 0x1000, 0x1000, 0x1000, 0x10440)
    data[0x440:0x446] = b".text\0"
    # Call a diagnostic import beyond the first page of native stubs.
    struct.pack_into("<2sI", data, 0x1000, b"\xff\x15", 0x11200 + 300 * 4)
    struct.pack_into("<301I", data, 0x1200, *([0x8000018F] * 300), 0x8000018E)
    return data


def run(root, data, execute):
    path = root / "test.xbe"
    path.write_bytes(data)
    options = ["--run", "--hdd-root", str(root / "hdd")] if execute else []
    result = subprocess.run([sys.argv[1], path, *options], timeout=4, capture_output=True,
                            env=dict(os.environ, SDL_VIDEODRIVER="dummy"))
    if result.returncode != 1:
        raise RuntimeError(f"expected controlled failure, got {result.returncode}: {result.stderr!r}")
    expected = b"[UNIMPLEMENTED ORDINAL] 398" if execute else b"XBE PARSE HATASI"
    if expected not in result.stderr:
        raise RuntimeError(f"missing {expected!r}: {result.stderr!r}")


with tempfile.TemporaryDirectory(prefix="xxcl-loader-") as folder:
    root = Path(folder)
    for debug in (False, True):
        run(root, fixture(debug), True)
    for offset, bad_value in [(0x10C, 0xFFFFFFFF), (0x120, 0x10FF0), (0x404, 0xFFF0),
                              (0x40C, 0xFFFFFFF0), (0x158, 0x11201 ^ 0x5B6D40B6)]:
        data = fixture()
        struct.pack_into("<I", data, offset, bad_value)
        run(root, data, False)
    # The table terminator cannot be borrowed from bytes outside the section.
    data = fixture()
    struct.pack_into("<I", data, 0x410, 0x200 + 301 * 4)
    run(root, data, False)
    run(root, fixture()[:-1], False)
