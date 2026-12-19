#!/usr/bin/env python3
"""Stage a trusted Omega ZIP on a disposable HDD. Execution requires --run."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parent


def retail_imports(image):
    def word(i):
        return struct.unpack_from('<I', image, i)[0]
    if image[:4] != b'XBEH':
        raise ValueError('Missing XBE header')
    base = word(0x104)
    table = word(0x120) - base
    address = word(0x158) ^ 0x5B6D40B6
    if address % 4 or table < 0 or table + word(0x11c)*56 > len(image):
        raise ValueError('Invalid section or import table')
    for i in range(word(0x11c)):
        section = table + 56*i
        offset = address - word(section+4)
        length = min(word(section+8), word(section+16))
        start = word(section+12)
        if not 0 <= offset < length or start + length > len(image):
            continue
        imports = []
        for pos in range(start+offset, start+length-3, 4):
            entry = word(pos)
            if not entry and imports:
                return imports
            if entry <= 0x80000000:
                break
            imports.append(entry & 0x7fffffff)
    raise ValueError('Invalid retail kernel imports')


def stage(archive, expected, out):
    data = archive.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != expected.lower():
        raise ValueError('Archive checksum mismatch')
    title = out / 'hdd/E/Apps/KodiOmega'
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    count = 0
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for member in z.infolist():
            if not member.filename.startswith('KodiOmega/') or member.is_dir():
                continue
            parts = member.filename.split('/')[1:]
            if any(not p or p in ('.', '..') or '\\' in p or ':' in p for p in parts):
                raise ValueError('Invalid title path')
            target = title.joinpath(*parts)
            target.parent.mkdir(parents=True, exist_ok=True)
            content = z.read(member)
            with target.open('xb') as stream:
                stream.write(content)
            if content != target.read_bytes():
                raise ValueError('Title file verification failed')
            count += 1
    image = (title/'default.xbe').read_bytes()
    executable_hash = hashlib.sha256(image).hexdigest()
    if (digest == '3bd0af54d89f998c284ef93240b340921ddae53969406f6cc802fa99dc877cf7'
            and executable_hash != '7017955ec2968eeeac58a9fdd088f105a23647f57270fd12aa6a83ab91ce1b5e'):
        raise ValueError('Beta 2 executable checksum mismatch')
    imports = retail_imports(image)
    exports = (ROOT/'src/kernel/exports.cpp').read_text()
    registered = set(map(int, re.findall(r'^\s*\{(\d+),', exports, re.M)))
    return dict(archive_sha256=digest, xbe_sha256=executable_hash,
                files_verified=count, imports=len(imports),
                missing=sorted(set(imports)-registered), executed=False)


def compare(frame, reference, out, size=(640, 480)):
    from PIL import Image, ImageChops, ImageStat
    def load(path):
        with Image.open(path) as im:
            return im.convert('RGB').resize(size, Image.Resampling.BOX)
    target, baseline = load(frame), load(reference)
    if min(max(ImageStat.Stat(im).stddev) for im in (target, baseline)) < 12:
        raise ValueError('Insufficient image detail')
    diff = ImageChops.difference(target, baseline)
    diff.save(out/'difference.png')
    return round(sum(ImageStat.Stat(diff).mean)/3, 3)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('sha256')
    parser.add_argument('out', type=Path)
    parser.add_argument('--binary', type=Path, default=ROOT/'build/xbe-inspect')
    parser.add_argument('--run', action='store_true', help='Run trusted native guest code with user permissions')
    parser.add_argument('--reference', type=Path)
    parser.add_argument('--flip', type=int, default=120)
    parser.add_argument('--seconds', type=int, default=45)
    args = parser.parse_args()
    if args.seconds <= 0 or args.flip < 1 or (args.reference and not args.run):
        parser.error('Provide positive limits and use --reference only with --run')
    out = args.out.resolve()
    report = stage(args.archive, args.sha256, out)
    try:
        if report['missing']:
            return 2
        if not args.run:
            return 0
        hdd = out/'hdd'
        cmd = [args.binary.resolve(), hdd/'E/Apps/KodiOmega/default.xbe']
        subprocess.run(cmd + ['--check-imports'], check=True, timeout=15)
        frame = out/'frame.bmp'
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', XXCL_CAPTURE_FRAME=str(frame),
                   XXCL_CAPTURE_NONBLACK='1', XXCL_CAPTURE_FLIP=str(args.flip),
                   XXCL_TRACE_KERNEL='1', XXCL_TRACE_MEMORY='1')
        with (out/'private.log').open('xb') as log:
            with subprocess.Popen(cmd + ['--omega-hdd', '--hdd-root', hdd, '--run'],
                                  cwd=out, env=env, stdout=log, stderr=subprocess.STDOUT) as proc:
                report['executed'] = True
                try:
                    report['exit_code'] = proc.wait(timeout=args.seconds)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
                    report['stopped_by_time_limit'] = True
        report['frame_captured'] = frame.is_file()
        if frame.is_file() and args.reference:
            report['mean_rgb_error'] = compare(frame, args.reference, out)
        if report.get('exit_code', 0) or not frame.is_file():
            return 1
        return 3 if report.get('mean_rgb_error', 0) > 8 else 0
    finally:
        print(json.dumps(report, indent=2))
        (out/'report.json').write_text(json.dumps(report, indent=2))


if __name__ == '__main__':
    sys.exit(main())
