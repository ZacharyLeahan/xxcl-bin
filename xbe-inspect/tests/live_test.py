"""Controller edges, repeat delay and release when the VM loses focus."""
import ctypes
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from omega_live import buttons, Controller, Pad, bindings


class MockDesktop:
    owner = 15
    def GetForegroundWindow(self):
        return 1

    def GetWindowThreadProcessId(self, hwnd, pid):
        pid._obj.value = self.owner

    def GetAsyncKeyState(self, key):
        return 0


class LiveTest(unittest.TestCase):
    def test_buttons(self):
        self.assertEqual(ctypes.sizeof(Pad), 16)
        for mask, expected in [(1,'u'), (2,'d'), (4,'l'), (8,'r'), (16,'s'), (32,'p'),
                               (256,'w'), (512,'k'), (4096,'a'), (8192,'b'),
                               (16384,'x'), (32768,'y')]:
            self.assertEqual(buttons(Pad(buttons=mask)), {expected})
        self.assertEqual(buttons(Pad(lx=18000, ly=-20000)), {'d'})
        self.assertEqual(buttons(Pad(lx=200)), set())

    def test_repeat_and_focus(self):
        ctrl = Controller.__new__(Controller)
        ctrl.user = MockDesktop()
        ctrl.previous, ctrl.next_repeat = set(), {}
        ctrl.active, ctrl.scan, ctrl.slot = False, 0, None
        state = Pad()
        def read(slot, pointer):
            if slot != 1:
                return 1167
            pointer._obj.buttons = state.buttons
            return 0
        ctrl.read = read
        with patch('omega_live.time.monotonic', side_effect=[1, 1.1, 1.3, 1.7, 2, 2.1]):
            self.assertEqual(ctrl.poll(15, True), [])
            state.buttons = 4098
            self.assertEqual(ctrl.poll(15, True), ['a','d'])
            self.assertEqual(ctrl.poll(15, True), [])
            self.assertEqual(ctrl.poll(15, True), ['d'])
            ctrl.user.owner = 16
            self.assertEqual(ctrl.poll(15, True), [])
            ctrl.user.owner = 15
            self.assertEqual(ctrl.poll(15, True), [])

    def test_unsupported_map(self):
        with self.assertRaises(ValueError):
            bindings((0, [], {}))


if __name__ == '__main__':
    unittest.main()
