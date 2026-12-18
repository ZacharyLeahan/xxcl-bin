#!/usr/bin/env python3
"""Run a private Omega ZIP in a disposable, offline Linux XXCL VM."""
import argparse
import base64
import binascii
import gzip
import hashlib
import json
from pathlib import Path
import re
import stat
import struct
import subprocess
import zlib

from omega_probe import compare, stage
from symbolize import base_entry, resolve, symbols

INIT = """#!/bin/busybox sh
export PATH=/bin HOME=/tmp PYTHONHOME=/usr
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
stty -F /dev/ttyS0 -igncr icrnl
ulimit -c 0
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy XXCL_TRACE_MEMORY=1
set -- /bin/xxcl /hdd/E/Apps/KodiOmega/default.xbe
"$@" --check-imports || poweroff -f
echo XXCL_START
set -- "$@" --run --omega-hdd --hdd-root /hdd
@COMMAND@
echo XXCL_DONE
poweroff -f
"""

PROBE = """
export XXCL_TRACE_DRAW=1
export XXCL_CAPTURE_FRAME=/tmp/guest.bmp XXCL_CAPTURE_NONBLACK=1 XXCL_CAPTURE_FLIP=@FLIP@
timeout -s KILL 90 "$@" >/tmp/log 2>&1 &
pid=$!
while kill -0 $pid 2>/dev/null; do
    sleep 1
    if grep -Eq 'blocked GET=.*reason=(unsupported|unmapped|invalid)' /tmp/log; then
        echo 'Stopped at blocked GPU packet'
        kill -9 $pid
        break
    fi
    if grep -q 'Captured guest surface' /tmp/log; then
        if kill -9 $pid; then echo XXCL_CAPTURE_STOP; fi
        break
    fi
    if [ $(stat -c %s /tmp/log) -gt 33554432 ]; then
        echo "Trace limit exceeded"
        kill -9 $pid
        break
    fi
done
wait $pid
echo "GUEST_EXIT=$?"
head -n 24 /tmp/log
grep -F '[DRAW]' /tmp/log | head -n 90
grep -E 'draws=|[.]ttf.*opened handle|[.]ttf.*failed' /tmp/log | tail -n 20
find /hdd -iname 'kodi.log' -exec tail -n 14 {} \\;
grep -E 'queued GET|Captured guest surface' /tmp/log | head -n 22
grep -E 'blocked GET|DMA JUMP|GUEST_EXIT|HalReturnToFirmware|Unable to create GUI' /tmp/log | tail -n 20
grep -Ei 'failed|error|unsupported|assert|fatal|crash|EIP=' /tmp/log | tail -n 40
tail -n 100 /tmp/log
if [ -s /tmp/guest.bmp ]; then
    stty -F /dev/ttyS1 115200 raw
    gzip -c /tmp/guest.bmp | base64 >/dev/ttyS1
fi
"""

GDB = r"""
set pagination off
set confirm off
set disable-randomization off
set debuginfod enabled off
add-auto-load-safe-path /lib/x86_64-linux-gnu/libthread_db.so.1
handle SIGSEGV nostop noprint pass
handle SIGUSR2 nostop noprint pass
define omega-pc
    info registers eip esp ebp eax ebx ecx edx esi edi
    x/8i $pc
end
define omega-threads
    info threads
    thread apply all bt 12
end
tbreak xbe::resolve_kernel_imports
run
tbreak *@PC@
continue
if $pc == @PC@
    printf "OMEGA_BREAK=%p\n", $pc
    omega-pc
end
"""


def overlay(hdd, command, pc, debugger=GDB):
    buf = bytearray()

    def add(path, mode, data=b''):
        name = path.encode() + b'\0'
        links = 2 if stat.S_ISDIR(mode) else 1
        fields = [len(buf)+1, mode, 0, 0, links, 0, len(data), 0, 0, 0, 0, len(name), 0]
        buf.extend(b'070701' + ''.join(f'{n:08x}' for n in fields).encode() + name)
        buf.extend(bytes(-len(buf) % 4))
        buf.extend(data)
        buf.extend(bytes(-len(buf) % 4))

    add('init', 0o100755, INIT.replace('@COMMAND@', command).encode())
    add('debug.gdb', 0o100644, debugger.replace('@PC@', hex(pc)).encode())
    add('hdd', 0o40755)
    for p in sorted(hdd.rglob('*')):
        name = p.relative_to(hdd.parent).as_posix()
        if p.is_dir():
            add(name, 0o40755)
        else:
            add(name, 0o100644, p.read_bytes())
    add('TRAILER!!!', 0)
    return gzip.compress(buf, 1)


def runtime(rt):
    sums = (rt/'SHA256SUMS').read_text().splitlines()
    expected = {name: digest for digest, name in (line.split() for line in sums)}
    for name in ('vmlinuz', 'root.cpio.gz'):
        data = (rt/name).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected.get(name):
            raise ValueError(f'Bad runtime checksum for {name}')
    return data, expected


def read_console(report, log, index, breakpoint_pc):
    report['executed'] = 'XXCL_START' in log
    hits = set(re.findall(r'(?:EIP|OMEGA_BREAK)=(0x[\da-fA-F]+)', log))
    if index:
        report['symbols'] = {h: resolve(index, int(h, 16)) for h in hits}
    marker = f'OMEGA_BREAK={breakpoint_pc:#x}' if breakpoint_pc else 'GUEST_EXIT=0'
    guest = re.search(r'^GUEST_EXIT=(\d+)$', log, re.M)
    if guest:
        report['guest_exit'] = int(guest[1])
        if not breakpoint_pc and report['guest_exit'] == 137 and 'XXCL_CAPTURE_STOP' in log.splitlines():
            marker = 'XXCL_CAPTURE_STOP'
            report['stopped_after_capture'] = True
    capture = re.search(r'Captured guest surface (\d+)x(\d+) at /tmp/guest\.bmp \(flip (\d+)\)', log)
    if capture:
        report['width'], report['height'], report['captured_flip'] = map(int, capture.groups())
    report['diagnostics'] = list(dict.fromkeys(
        line for line in log.splitlines() if any(key in line for key in
        ('[NV2A] blocked', '[CRASH]', 'system halted', 'Trace limit exceeded'))))[:12]
    report['failures'] = [s for s in ('[CRASH]', 'Unable to create GUI', 'HalReturnToFirmware(Routine:',
                          'FATAL:', '[NV2A] blocked', 'system halted', 'Trace limit exceeded') if s in log]
    return report['executed'] and marker in log.splitlines() and 'XXCL_DONE' in log and not report['failures']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('zip', type=Path)
    parser.add_argument('sha256')
    parser.add_argument('out', type=Path)
    for key in ('runtime', 'qemu', 'pe', 'map'):
        parser.add_argument('--'+key, type=Path, required=key in ('runtime', 'qemu'))
    parser.add_argument('--break-at', help='LLD symbol, entry or hex XBE address')
    parser.add_argument('--interactive', action='store_true')
    parser.add_argument('--flip', type=int, default=1, help='First eligible guest frame number')
    parser.add_argument('--reference', type=Path, help='Compare a private known-good frame with Pillow')
    parser.add_argument('--max-mae', type=float, default=8.0)
    args = parser.parse_args()
    if args.reference and (args.interactive or args.break_at or not args.reference.is_file()):
        parser.error('Supply an existing reference only for a frame capture')
    if not 0 <= args.max_mae <= 255:
        parser.error('Expected RGB error threshold between 0 and 255')
    if bool(args.pe) != bool(args.map):
        parser.error('Use --pe and --map together')
    root, sums = runtime(args.runtime)
    out = args.out
    report = stage(args.zip, args.sha256, out)
    hdd = out/'hdd'
    image = (hdd/'E/Apps/KodiOmega/default.xbe').read_bytes()
    index = symbols(image, args.pe.read_bytes(), args.map) if args.pe else None
    target = args.break_at or 'entry'
    pc = base_entry(image)
    if target.startswith('0x'):
        pc = int(target, 16)
        if not 0 < pc <= 0xffffffff:
            parser.error('Invalid 32-bit address')
    elif target != 'entry':
        matches = [a for a, (name, _) in index[2].items() if name == target] if index else []
        if len(matches) != 1:
            parser.error('Expected one matching symbol in --pe and --map')
        pc = matches[0]
    if args.flip < 0:
        parser.error('Expected a nonnegative flip number')
    command = PROBE.replace('@FLIP@', str(args.flip))
    if args.interactive or args.break_at:
        print(f'Breakpoint {target} at {pc:#x}', flush=True)
        mode = '' if args.interactive else '-batch'
        command = f'gdb --data-directory=/usr/share/gdb -nx -q {mode} -x /debug.gdb --args "$@" </dev/ttyS0'
    initrd = out/'initrd'
    initrd.write_bytes(root + bytes(-len(root) % 4) + overlay(hdd, command, pc))
    qemu = args.qemu.resolve()
    cmd = [str(qemu)]
    if (qemu.parent/'share/bios-256k.bin').exists():
        cmd += ['-L', str(qemu.parent/'share')]
    cmd += ['-accel', 'tcg', '-cpu', 'max', '-smp', '2', '-m', '1024',
            '-net', 'none', '-display', 'none', '-no-reboot', '-monitor', 'none',
            '-serial', 'stdio' if args.interactive else 'file:console.log',
            '-kernel', str((args.runtime/'vmlinuz').resolve()), '-initrd', 'initrd',
            '-append', 'console=ttyS0,115200 quiet loglevel=3 rdinit=/init panic=1 ia32_emulation=on']
    probe = not (args.interactive or args.break_at)
    if probe:
        cmd += ['-serial', 'file:frame.b64']
        report['minimum_flip'] = args.flip
    report.update(runtime=sums, target=None if probe else target)
    try:
        result = subprocess.run(cmd, cwd=out, timeout=None if args.interactive else 280)
        report['qemu_exit'] = result.returncode
    except subprocess.TimeoutExpired:
        report['timeout'] = True
    finally:
        initrd.unlink(missing_ok=True)
    ok = report.get('qemu_exit') == 0
    if not args.interactive:
        console = out/'console.log'
        log = console.read_text(errors='replace') if console.exists() else ''
        passed = read_console(report, log, index, pc if args.break_at else None)
        if probe:
            report['queued'] = [line for line in log.splitlines() if '[NV2A] queued' in line][:20]
            try:
                frame = gzip.decompress(base64.b64decode((out/'frame.b64').read_bytes()))
                if len(frame) < 54 or not frame.startswith(b'BM'):
                    raise ValueError('Missing or truncated guest BMP')
                if (struct.unpack_from('<I', frame, 2)[0] != len(frame)
                        or struct.unpack_from('<ii', frame, 18) != (report.get('width'), report.get('height'))
                        or report.get('captured_flip', -1) < args.flip):
                    raise ValueError('Guest frame differs from capture log')
                (out/'guest.bmp').write_bytes(frame)
                report['frame_sha256'] = hashlib.sha256(frame).hexdigest()
                if args.reference:
                    report['reference_sha256'] = hashlib.sha256(args.reference.read_bytes()).hexdigest()
                    report['max_mae'] = args.max_mae
                    report['mae'] = compare(out/'guest.bmp', args.reference, out,
                                            (report['width'], report['height']))
                    if report['mae'] > args.max_mae:
                        report['failures'].append('Reference frame mismatch')
                        passed = False
            except (ImportError, OSError, EOFError, ValueError, binascii.Error, zlib.error) as error:
                report['frame_error'] = str(error)
                passed = False
        ok = ok and passed
    else:
        report['executed'] = None  # interactive terminal is not recorded
    report['success'] = ok
    summary = json.dumps(report, indent=2)
    (out/'report.json').write_text(summary+'\n')
    print(summary)
    return 0 if ok else 1


if __name__ == '__main__':
    raise SystemExit(main())
