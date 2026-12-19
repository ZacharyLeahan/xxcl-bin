"""Controller edges, repeat delay and release when the VM loses focus."""
import ctypes
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from omega_live import buttons, Controller, Pad, bindings
from omega_exercise import settled_capture, wait_new_frame, require_menu_highlight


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

    def test_disconnect_and_new_slot(self):
        ctrl = Controller.__new__(Controller)
        ctrl.user = MockDesktop()
        ctrl.previous, ctrl.next_repeat = set(), {}
        ctrl.active, ctrl.scan, ctrl.slot = False, 0, None
        connected = {0: 0}
        def read(slot, pointer):
            if slot not in connected:
                return 1167
            pointer._obj.buttons = connected[slot]
            return 0
        ctrl.read = read
        with patch('omega_live.time.monotonic', side_effect=[1, 1.1, 1.2, 1.5, 2.3, 2.4]):
            self.assertEqual(ctrl.poll(15, True), [])
            connected[0] = 2
            self.assertEqual(ctrl.poll(15, True), ['d'])
            self.assertEqual(ctrl.sources, {'d':'XInput'})
            connected.clear()
            self.assertEqual(ctrl.poll(15, True), [])
            self.assertIsNone(ctrl.slot)
            connected[3] = 0
            self.assertEqual(ctrl.poll(15, True), [])
            self.assertEqual(ctrl.poll(15, True), [])
            self.assertEqual(ctrl.slot, 3)
            connected[3] = 1
            ctrl.user.GetAsyncKeyState = lambda key: 0x8000 if key == 0x26 else 0
            self.assertEqual(ctrl.poll(15, True), ['u'])
            self.assertEqual(ctrl.sources, {'u':'both'})

    def test_unsupported_map(self):
        with self.assertRaises(ValueError):
            bindings((0, [], {}))

    def test_settled_capture_waits_for_animation(self):
        frames = iter([b'fading', b'almost', b'settled', b'settled'])
        captures, heartbeats = [], []
        def capture(attempt):
            captures.append(attempt)
            return next(frames)
        self.assertEqual(settled_capture(capture, lambda: heartbeats.append(True), lambda f: f),
                         b'settled')
        self.assertEqual(captures, [1,2,3,4])
        self.assertEqual(len(heartbeats), 3)

    def test_settled_capture_is_bounded_and_preserves_failure(self):
        captures = []
        def capture(attempt):
            captures.append(attempt)
            return attempt
        with self.assertRaisesRegex(RuntimeError, 'did not settle after 5 captures'):
            settled_capture(capture, lambda: None, lambda f: f)
        self.assertEqual(captures, [1,2,3,4,5])
        with self.assertRaisesRegex(RuntimeError, 'heartbeat stalled'):
            settled_capture(capture, lambda: (_ for _ in ()).throw(
                RuntimeError('heartbeat stalled')), lambda f: f)
        with self.assertRaises(ValueError):
            settled_capture(capture, lambda: None, lambda f: f, attempts=1)

    def test_settled_capture_does_not_accept_one_frozen_frame(self):
        events = []
        def advance():
            events.append('heartbeat')
        def capture(attempt):
            events.append(attempt)
            return b'static'
        self.assertEqual(settled_capture(capture, advance, lambda f: f), b'static')
        self.assertEqual(events, [1,'heartbeat',2])


    def test_settled_capture_rejects_wrong_highlight(self):
        frame = settled_capture(lambda _: (100,0), lambda: None, lambda f: f)
        with self.assertRaisesRegex(RuntimeError, 'Unexpected menu highlight watch'):
            require_menu_highlight('watch', *frame)
        require_menu_highlight('home', *frame)
        require_menu_highlight('watch', 0, 100)

    def test_new_heartbeat_is_strictly_monotonic(self):
        replies = iter(['FRAME 20 1\n', 'FRAME 10 2\n', 'FRAME 30 3\n'])
        self.assertEqual(wait_new_frame(lambda pattern, seconds: next(replies), 20), 30)
        with patch('omega_exercise.time.monotonic', side_effect=[0,31]):
            with self.assertRaisesRegex(RuntimeError, 'No new guest frame'):
                wait_new_frame(lambda pattern, seconds: 'FRAME 20 1\n', 20)


if __name__ == '__main__':
    unittest.main()
