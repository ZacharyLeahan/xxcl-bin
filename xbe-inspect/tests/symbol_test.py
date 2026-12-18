"""Small synthetic PE/XBE pair, without guest code."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from symbolize import resolve, symbols


class SymbolTest(unittest.TestCase):
    def test_exact_code(self):
        pe = bytearray(1024)
        pe[:2] = b'MZ'
        struct.pack_into('<I', pe, 60, 64)
        struct.pack_into('<4sHH', pe, 64, b'PE\0\0', 0x14c, 1)
        struct.pack_into('<H', pe, 84, 224)
        struct.pack_into('<H', pe, 88, 267)
        struct.pack_into('<I', pe, 104, 4096)
        struct.pack_into('<I', pe, 116, 65536)
        struct.pack_into('<8s4I', pe, 312, b'.text', 512, 4096, 512, 512)
        xbe = bytearray(1024)
        xbe[:4] = b'XBEH'
        struct.pack_into('<I', xbe, 0x104, 65536)
        struct.pack_into('<4I', xbe, 0x11c, 1, 0x10180, 0, 0x11000 ^ 0xa8fc57ab)
        struct.pack_into('<4I', xbe, 0x184, 0x11000, 512, 512, 512)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'title.map'
            path.write_text(' 0001:00000000 _start 0000000000011000 main.obj\n')
            index = symbols(xbe, pe, path)
            self.assertEqual(resolve(index, 0x11007), '_start+0x7 (main.obj)')
            self.assertIn('outside', resolve(index, 0x11200))
            xbe[516] ^= 1
            with self.assertRaises(ValueError):
                symbols(xbe, pe, path)


if __name__ == '__main__':
    unittest.main()
