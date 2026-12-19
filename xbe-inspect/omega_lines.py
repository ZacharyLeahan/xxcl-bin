"""Recover approximate release lines from an optimized Clang CodeView sidecar.
Only accepts i386 COMDAT functions matching the mapped XBE except fixups.
"""
import hashlib
from pathlib import Path
import struct


def lines(obj, source, image, index):
    data = Path(obj).read_bytes()
    src = Path(source)
    raw = src.read_bytes()
    digest = hashlib.md5(raw).digest()
    text = raw.decode('utf-8', 'replace').splitlines()
    if data[:2] != b'L\x01':
        raise ValueError('Expected i386 COFF')
    def word(offset):
        return struct.unpack_from('<H', data, offset)[0]

    def integer(offset):
        return struct.unpack_from('<I', data, offset)[0]

    def cstring(offset):
        return data[offset:data.index(0, offset)].decode('utf-8', 'replace')

    symbols = integer(8)
    strings = symbols + 18 * integer(12)
    sections = [20 + i*40 for i in range(word(2))]
    addresses = {name: a for a, (name, _) in index[2].items()}
    code = index[1][0]
    base = struct.unpack_from('<I', image, 0x104)[0]
    table = struct.unpack_from('<I', image, 0x120)[0] - base
    for i in range(struct.unpack_from('<I', image, 0x11c)[0]):
        address, _, start, size = struct.unpack_from('<4I', image, table+56*i+4)
        if address <= code < address + size:
            break
    else:
        raise ValueError('Missing XBE code')

    def relocations(p):
        start = integer(p+24)
        for r in range(start, start + 10 * word(p+32), 10):
            yield integer(r), symbols + integer(r+4)*18, word(r+8)

    def matches(p, pc, length):
        if integer(p+16) != length or pc + length > index[0]:
            return False
        linked = start + pc - address
        body = bytearray(data[integer(p+20):integer(p+20)+length])
        for offset, _, kind in relocations(p):
            if kind not in (6, 20) or offset+4 > length:
                return False
            body[offset:offset+4] = image[linked+offset:linked+offset+4]
        return body == image[linked:linked+length]

    blocks = []
    checks = None
    for p in sections:
        if data[p:p+8] != b'.debug$S':
            continue
        rel = {r:s for r,s,k in relocations(p) if k == 11}
        begin = integer(p+20)
        t = begin + 4
        end = begin + integer(p+16)
        while t+8 <= end:
            kind, length = struct.unpack_from('<II', data, t)
            t += 8
            if t+length > end:
                raise ValueError('Truncated CodeView block')
            if kind == 244:
                checks = t
            if kind == 242 and t-begin in rel:
                blocks.append((rel[t-begin], t, t+length))
            t += (length+3) & ~3

    result = {}
    for sym, t, end in blocks:
        name = cstring(strings+integer(sym+4)) if not integer(sym) else data[sym:sym+8].rstrip(b'\0').decode()
        pc = addresses.get(name)
        section = word(sym+12)
        if not pc or not section or section > len(sections) or integer(sym+8) or integer(t):
            continue
        if not matches(sections[section-1], pc, integer(t+8)):
            continue
        pos = t+12
        while pos+12 <= end and checks:
            file, count, span = struct.unpack_from('<III', data, pos)
            if span < 12+8*count or pos+span > end:
                raise ValueError('Invalid CodeView line records')
            if data[checks+file+4:checks+file+22] == b'\x10\x01'+digest:
                for j in range(pos+12, pos+12+count*8, 8):
                    n = integer(j+4) & 0xffffff
                    if 0 < n <= len(text) and integer(j) < integer(t+8):
                        result[pc+integer(j)] = (src.name, n, text[n-1].strip())
            pos += span
    if not result:
        raise ValueError('No matching CodeView lines for '+str(source))
    return result
