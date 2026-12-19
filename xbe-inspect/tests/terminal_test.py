"""No release files required. Exercise the detached fault report parser."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from omega_live import terminal_fault


class TerminalTest(unittest.TestCase):
    def decode(self, log):
        index = (0xa00000, [0x10000, 0x9db9d0],
                 {0x10000: ('caller','test'), 0x9db9d0: ('_memmove','test')})
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            (out/'console.log').write_text(log)
            terminal_fault(out,index,{})
            path = out/'terminal-fault.json'
            return json.loads(path.read_text()) if path.exists() else None

    def test_mmio(self):
        self.assertIsNone(self.decode('received signal SIGSEGV\n0x00bc0d1d in ?? ()'))

    def test_old_log(self):
        report = self.decode('[CRASH] SIGSEGV address=0x42\nEIP=0x009DBA36\n')
        self.assertNotIn('copy',report)
        self.assertEqual(report['frame_pointer_candidates'],[])

    def test_saved_copy_stack(self):
        words = [1,2,3,4,0x10005,0x4000,0x4010,32]
        report = self.decode('[CRASH] SIGSEGV address=0x0\nEIP=0x009DBA36\n' +
                             ''.join('STACK='+hex(v)+'\n' for v in words) +
                             'EBP_RETURN=0x1000a\n')
        self.assertEqual(report['copy']['caller_return']['symbol'],'caller+0x5 (test)')
        self.assertEqual(report['copy']['length'],32)
        self.assertEqual(report['copy']['destination'],'0x4000')
        self.assertEqual(report['copy']['source'],'0x4010')
        self.assertEqual(report['frame_pointer_candidates'][0]['pc'],'0x1000a')


if __name__ == '__main__':
    unittest.main()
