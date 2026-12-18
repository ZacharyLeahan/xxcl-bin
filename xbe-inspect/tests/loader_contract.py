"""Exercise the XBE parser and the native import table with an original guest."""
import hashlib
import json
import zipfile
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



# Retail Omega Beta 2 import numbers only. All guest instructions below are
# generated here. No title executable, assets, firmware or private profile.
OMEGA = (1, 2, 3, 4, 8, 15, 17, 24, 29, 44, 45, 46, 47, 49, 50, 51, 52, 53, 57, 58,
         67, 69, 98, 99, 100, 103, 104, 107, 108, 109, 112, 119, 125, 126, 127, 128,
         129, 132, 137, 139, 142, 143, 145, 151, 156, 159, 161, 164, 165, 166, 168,
         171, 173, 175, 178, 180, 181, 184, 187, 189, 190, 193, 196, 198, 199, 202,
         203, 205, 207, 210, 211, 215, 217, 218, 219, 222, 226, 233, 234, 236, 238,
         246, 250, 252, 253, 255, 258, 259, 277, 289, 291, 294, 301, 304, 305, 306,
         322, 324, 326, 335, 336, 337, 340, 360, 363)


def omega_guest(root):
    data = fixture()
    data[0x1000:] = bytes(4096)
    for i, ordinal in enumerate(OMEGA):
        struct.pack_into("<I", data, 0x1200 + 4*i, ordinal | 0x80000000)

    def call(ordinal):
        return struct.pack("<2sI", b"\xff\x15", 0x11200 + 4*OMEGA.index(ordinal))

    def push(value):
        return struct.pack("<BI", 0x68, value)

    # XODK returns from its entry point after creating the main thread.
    # Read the Xbox power-on multiplier just like the XODK clock initializer.
    entry = b"\xb9\x2a\x00\x00\x00\x0f\x32\x3d\x00\x00\x00\x01\x74\x02\x0f\x0b"
    entry += b"\x85\xd2\x74\x02\x0f\x0b"
    entry += b"\x9c\xfa\x9d\xfa\xfb"  # PUSHFD, CLI, POPFD, CLI, STI
    entry += b"".join(push(x) for x in (0, 0, 0, 0, 0x11100, 0, 20, 65536, 0, 0x11400))
    entry += call(255) + b"\x31\xc0\xc3"
    data[0x1000:0x1000+len(entry)] = entry
    # Check KTHREAD.TlsData, its self pointer and a fastcall atomic increment.
    worker = call(104) + b"\x8b\x48\x28\x8d\x41\x04\x39\x01\x74\x02\x0f\x0b"
    worker += b"\xa8\x0f\x74\x02\x0f\x0b"  # XODK requires (TlsData + 4) % 16 == 0
    worker += b"\x89\xc1" + call(53) + b"\x83\xf8\x01\x74\x02\x0f\x0b"
    worker += push(0x11440) + call(181) + b"\x85\xc0\x74\x02\x0f\x0b"
    worker += push(0x11480) + call(8) + b"\x83\xc4\x04" + call(360)
    data[0x1100:0x1100+len(worker)] = worker
    struct.pack_into("<I", data, 0x1440, 36)
    marker = b"XXCL worker ready"
    data[0x1480:0x1481+len(marker)] = marker + b"\0"
    path = root / "omega-test.xbe"
    path.write_bytes(data)
    cmd = [sys.argv[1], path]
    check = subprocess.run(cmd + ["--check-imports"], capture_output=True, timeout=4, check=True)
    if b"0 missing of 105 imports" not in check.stdout:
        raise RuntimeError(check.stdout)
    result = subprocess.run(cmd + ["--run", "--hdd-root", str(root / "guest")],
                            capture_output=True, timeout=5, env=dict(os.environ, SDL_VIDEODRIVER="dummy"))
    # Exercise the private ZIP staging path with the generated image too.
    archive = root / "synthetic.zip"
    with zipfile.ZipFile(archive, "w") as z:
        z.writestr("KodiOmega/default.xbe", data)
        z.writestr("KodiOmega/portable_data/README.txt", "test")
    probe = Path(__file__).resolve().parents[1] / "omega_probe.py"
    destination = root / "staged"
    args = [sys.executable, str(probe), str(archive), hashlib.sha256(archive.read_bytes()).hexdigest(),
            str(destination), "--binary", sys.argv[1], "--run", "--seconds", "3"]
    trial = subprocess.run(args, capture_output=True, timeout=5)
    # This fixture exits via HalInitiateShutdown without a frame, which must fail the frame check.
    report = json.loads((destination / "report.json").read_text())
    if (trial.returncode != 1 or report.get("frame_captured") is not False
            or report.get("exit_code") != 0 or report["imports"] != 105
            or marker not in (destination / "private.log").read_bytes()):
        raise RuntimeError((report, trial.stderr))
    if result.returncode or marker not in result.stderr:
        raise RuntimeError((result.returncode, result.stderr))


with tempfile.TemporaryDirectory(prefix="xxcl-loader-") as folder:
    root = Path(folder)
    omega_guest(root)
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
