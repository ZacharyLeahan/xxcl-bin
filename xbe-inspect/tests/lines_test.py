"""Synthetic line map. No private source, object or XBE required."""
from pathlib import Path
import hashlib
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from omega_lines import lines


class SourceTest(unittest.TestCase):
    def test_code_and_source_must_match(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)/'example.cpp'
            src.write_bytes(b'// line one')
            obj = Path(tmp)/'example.obj'
            data = bytearray(400)
            pack = lambda fmt, at, *values: struct.pack_into('<'+fmt, data, at, *values)
            pack('HHIII', 0, 0x14c, 2, 0, 100, 1)
            pack('II', 36, 2, 120)
            pack('8sIH', 100, b'entry', 0, 1)
            data[120:122] = b'\x90\xc3'
            pack('8s', 60, b'.debug$S')
            pack('III', 76, 76, 140, 220)
            pack('H', 92, 1)
            pack('III', 140, 4, 244, 24)
            pack('IBB16s', 152, 1, 16, 1, hashlib.md5(src.read_bytes()).digest())
            pack('IIIIIIIIII', 176, 242, 32, 0, 0, 2, 0, 1, 20, 0, 1)
            pack('IIH', 220, 44, 0, 11)
            obj.write_bytes(data)
            image = bytearray(400)
            struct.pack_into('<I', image, 0x104, 0x10000)
            struct.pack_into('<II', image, 0x11c, 1, 0x10130)
            struct.pack_into('<4I', image, 0x134, 0x11000, 2, 380, 2)
            image[380:382] = data[120:122]
            index = (0x11002, [0x11000], {0x11000: ('entry', 'example.obj')})
            self.assertEqual(lines(obj, src, image, index)[0x11000], ('example.cpp', 1, '// line one'))
            image[380] = 0
            with self.assertRaises(ValueError):
                lines(obj, src, image, index)
            image[380] = 0x90
            src.write_bytes(b'// stale source')
            with self.assertRaises(ValueError):
                lines(obj, src, image, index)


if __name__ == '__main__':
    unittest.main()
