#!/usr/bin/env python3
"""Live Windows controller and debugger for a disposable Kodi XXCL VM."""
import argparse
import ctypes
import json
import os
from pathlib import Path
import queue
import re
import subprocess
import threading
import time
import uuid

from omega_vm import GDB, overlay, runtime
from omega_probe import stage
from symbolize import symbols, resolve

DEBUG = GDB.split('tbreak xbe::resolve_kernel_imports')[0] + r"""
set editing off
set style enabled off
set width 0
set print thread-events off
handle SIGTRAP nostop noprint pass
define resume
    handle SIGTRAP stop print nopass
    detach
    quit
end
echo Paused. Use info threads, thread N, omega-pc, omega-threads, or resume.\n
"""

LIVE = r"""
export XXCL_OMEGA_LIVE=@BINDING@
stty -F /dev/ttyS1 115200 raw -echo || poweroff -f
ln -s /dev/ttyS1 /tmp/pad
stty -F /dev/ttyS0 raw -echo
exec </dev/ttyS0 >/dev/ttyS0 2>&1
"$@" 3>/dev/ttyS0 >/dev/null 2>/tmp/errors &
pid=$!
cat > /tmp/live-console <<'END_CONSOLE'
pid=$1
while kill -0 $pid 2>/dev/null; do
    read -n 1 -t 1 key || continue
    case "$key" in
        q) kill -9 $pid; break ;;
        '!') echo DEBUG_START
             stty sane -echo
             gdb --data-directory=/usr/share/gdb -nx -q /bin/xxcl -p "$pid" -x /debug.gdb
             stty raw -echo
             echo DEBUG_END ;;
    esac
done
END_CONSOLE
setsid -c sh /tmp/live-console "$pid"
exec </dev/ttyS0 >/dev/ttyS0 2>&1
wait $pid
echo "XXCL_EXIT=$?"
tail -n 35 /tmp/errors
"""


def bindings(index):
    records = index[2]
    def one(*allowed):
        hits = [address for address, (name, _) in records.items() if name in allowed]
        if len(hits) != 1:
            raise ValueError('Missing or ambiguous Kodi input symbol ' + allowed[0])
        return hits[0]
    return (one('__ZN13CInputManager7ProcessEif'),
            one('__ZN11PERIPHERALS12CPeripherals15GetNextKeypressEfR4CKey'),
            one('__ZN4CKeyC2Ejj', '__ZN4CKeyC1Ejj'))


def prepare(args):
    root, sums = runtime(args.runtime)
    out = args.out.resolve()
    report = stage(args.zip, args.sha256, out)
    hdd = out/'hdd'
    image = (hdd/'E/Apps/KodiOmega/default.xbe').read_bytes()
    index = symbols(image, args.pe.read_bytes(), args.map)
    binding = ','.join(f'{pc:x}' for pc in bindings(index))
    report.update(runtime=sums, live_input=binding)
    (out/'session.json').write_text(json.dumps(report, indent=2))
    command = LIVE.replace('@BINDING@', binding)
    extra = overlay(hdd, command, 0, DEBUG)
    (out/'initrd').write_bytes(root + bytes(-len(root) % 4) + extra)
    qemu = args.qemu.resolve()
    cmd = [str(qemu)]
    if (qemu.parent/'share/bios-256k.bin').exists():
        cmd.extend(['-L', str(qemu.parent/'share')])
    cmd += ['-name', 'Kodi Omega - XXCL', '-accel', 'tcg', '-cpu', 'max', '-smp', '2',
            '-m', '1024', '-net', 'none', '-no-reboot', '-vga', 'none',
            '-device', 'VGA,addr=02.0', '-display', 'sdl', '-monitor', 'none',
            '-serial', 'stdio', '-kernel', str((args.runtime/'vmlinuz').resolve()),
            '-initrd', 'initrd', '-append',
            'console=ttyS0,115200 quiet loglevel=3 rdinit=/init panic=1 ia32_emulation=on nomodeset']
    cmd.extend(['-serial', 'pipe:xxcl-pad-' + uuid.uuid4().hex])
    return cmd, index


class Pad(ctypes.Structure):
    _fields_ = [('packet', ctypes.c_uint32), ('buttons', ctypes.c_uint16),
                ('lt', ctypes.c_uint8), ('rt', ctypes.c_uint8),
                ('lx', ctypes.c_int16), ('ly', ctypes.c_int16),
                ('rx', ctypes.c_int16), ('ry', ctypes.c_int16)]


def buttons(pad):
    result = {key for i, key in enumerate('udlrsp--wk--abxy')
              if key != '-' and pad.buttons & (1 << i)}
    if max(abs(pad.lx), abs(pad.ly)) > 17000:
        if abs(pad.lx) > abs(pad.ly):
            result.add('r' if pad.lx > 0 else 'l')
        else:
            result.add('u' if pad.ly > 0 else 'd')
    return result


def launch(cmd, out):
    return subprocess.Popen(cmd, cwd=out, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, bufsize=0, creationflags=subprocess.CREATE_NO_WINDOW)


def pad_pipe(cmd, proc):
    name = next(s[5:] for s in cmd if s.startswith('pipe:xxcl-pad-'))
    for _ in range(150):
        if proc.poll() is not None:
            raise RuntimeError('VM exited during startup. See console.log')
        try:
            return open('\\\\.\\pipe\\' + name, 'r+b', buffering=0)
        except OSError:
            time.sleep(.05)
    raise RuntimeError('Controller pipe did not open')


def stream(proc, out, events):
    with (out/'console.log').open('wb') as log:
        while chunk := proc.stdout.read(4096):
            log.write(chunk)
            log.flush()
            events.put(chunk.decode('utf-8', 'replace'))
    events.put(None)


def arguments():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('zip', type=Path)
    p.add_argument('sha256')
    p.add_argument('out', type=Path)
    for k in ('runtime', 'qemu', 'pe', 'map'):
        p.add_argument('--'+k, type=Path, required=True)
    return p.parse_args()


KEYS = {0x26:'u', 0x28:'d', 0x25:'l', 0x27:'r', 13:'a', 8:'b', 27:'b',
        88:'x', 89:'y', 32:'s', 9:'p', 81:'w', 69:'k', 0x7b:'!'}


class Controller:
    def __init__(self):
        self.read = ctypes.WinDLL('xinput1_4').XInputGetState
        self.user = ctypes.WinDLL('user32')
        self.user.GetForegroundWindow.restype = ctypes.c_void_p
        self.user.GetWindowThreadProcessId.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_ulong)]
        self.previous = set()
        self.next_repeat = {}
        self.active = False
        self.slot = None
        self.scan = 0

    def poll(self, pid, enabled):
        now = time.monotonic()
        pad = Pad()
        held = set()
        if self.slot is not None or now >= self.scan:
            if self.slot is not None and self.read(self.slot, ctypes.byref(pad)):
                self.slot = None
            if self.slot is None:
                self.scan = now + 1
                for i in range(4):
                    if self.read(i, ctypes.byref(pad)) == 0:
                        self.slot = i
                        break
            if self.slot is not None:
                held = buttons(pad)
        owner = ctypes.c_ulong()
        self.user.GetWindowThreadProcessId(self.user.GetForegroundWindow(), ctypes.byref(owner))
        active = enabled and owner.value == pid
        if active:
            held.update(key for vk, key in KEYS.items() if self.user.GetAsyncKeyState(vk) & 0x8001)
        fresh = []
        for key in sorted(held):
            if not active or not self.active:
                self.next_repeat[key] = now + .5
            elif key not in self.previous:
                fresh.append(key)
                self.next_repeat[key] = now + .5
            elif key in 'udlr' and now >= self.next_repeat.get(key, now + 1):
                fresh.append(key)
                self.next_repeat[key] = now + .22
        self.previous = held
        self.active = active
        return fresh


def panel(args, cmd, index):
    import tkinter as tk
    from tkinter import ttk
    from tkinter.scrolledtext import ScrolledText

    control = Controller()
    root = tk.Tk()
    root.title('XXCL  |  Kodi debugger')
    root.geometry('710x490+16+40')
    root.minsize(650, 360)
    status = tk.StringVar(value='Starting offline VM')
    device = tk.StringVar()
    ttk.Label(root, textvariable=status, font=('Segoe UI', 12, 'bold')).pack(anchor='w', padx=12, pady=6)
    ttk.Label(root, textvariable=device).pack(anchor='w', padx=12)
    ttk.Label(root, text='Focus Kodi for input    Arrows · Enter · Backspace · X/Y    F12 pauses in GDB').pack(anchor='w', padx=12)
    bar = ttk.Frame(root)
    bar.pack(fill='x', padx=10, pady=6)
    log = ScrolledText(root, bg='#101922', fg='#e4edf6', font=('Consolas', 10), height=14, state='disabled')
    log.pack(fill='both', expand=True, padx=10)
    line = ttk.Entry(root, font=('Consolas', 11))
    line.pack(fill='x', padx=10, pady=6)
    ttk.Label(root, text='GDB command or  resolve 0xADDRESS  /  symbol NAME  /  break-at NAME').pack(anchor='w', padx=10, pady=4)
    proc = launch(cmd, args.out)
    events = queue.Queue()
    threading.Thread(target=stream, args=(proc, args.out, events), daemon=True).start()
    try:
        pad = pad_pipe(cmd, proc)
    except Exception:
        proc.kill()
        proc.wait()
        raise
    mode = 'boot'
    partial = ''
    last_frame = ''
    slot = -1
    last_update = time.monotonic()

    def output(text):
        log.configure(state='normal')
        log.insert('end', text)
        if int(log.index('end').split('.')[0]) > 1500:
            log.delete('1.0', '501.0')
        log.see('end')
        log.configure(state='disabled')

    commands = queue.Queue()
    def write_console():
        # The emulated UART has a small FIFO. Pace commands independently
        # from the UI so long expressions cannot block Tk or lose a newline.
        try:
            while True:
                text = commands.get()
                if text is None:
                    return
                for byte in text.encode():
                    proc.stdin.write(bytes([byte]))
                    time.sleep(.025)
        except (OSError, ValueError):
            return

    threading.Thread(target=write_console, daemon=True).start()
    send = commands.put

    def pause():
        nonlocal mode
        if mode == 'play':
            mode = 'attaching'
            status.set('Attaching GDB…')
            send('!')

    def issue(command):
        if not command:
            return
        action, _, param = command.partition(' ')
        if action == 'resolve':
            try:
                output(resolve(index, int(param, 0)) + '\n')
            except ValueError:
                output('Expected a hex address\n')
            return
        if action in ('symbol', 'break-at'):
            found = [(a, s) for a, (s, _) in index[2].items() if param and param in s]
            for address, name in found[:12]:
                output(f'{address:#x}  {name}\n')
            if len(found) != 1 or action == 'symbol':
                output(f'{len(found)} matches\n')
                return
            command = f'break *{found[0][0]:#x}'
        if mode == 'debug':
            if command in ('quit', 'q', 'detach'):
                command = 'resume'
            output(command + '\n')
            send(command + '\n')
        else:
            output('Pause Kodi to run GDB commands.\n')

    def submit(event):
        command = line.get().strip()
        line.delete(0, 'end')
        issue(command)

    line.bind('<Return>', submit)

    def next_key():
        if mode != 'debug':
            output('Pause Kodi first, then click Next key.\n')
            return
        hits = [a for a, (s, _) in index[2].items() if s == '__ZN13CInputManager5OnKeyERK4CKey']
        if len(hits) != 1:
            output('CInputManager::OnKey symbol unavailable.\n')
            return
        issue(f'tbreak *{hits[0]:#x}')
        issue('signal 0')
        output('Focus Kodi and press a button to break in CInputManager::OnKey.\n')

    for label, callback in [('Pause / attach', pause), ('Registers', lambda: issue('omega-pc')),
                            ('Threads', lambda: issue('info threads')), ('Resume / detach', lambda: issue('resume')),
                            ('Next key', next_key),
                            ('Interrupt', lambda: send('\x03') if mode == 'debug' else None)]:
        ttk.Button(bar, text=label, command=callback).pack(side='left', padx=2)


    def handle(text):
        nonlocal mode, last_frame, last_update
        if text.startswith('FRAME '):
            fields = text.split()
            if len(fields) == 3:
                last_frame = f'Frame {fields[1]}  ·  {fields[2]} draws'
                last_update = time.monotonic()
                if mode == 'play':
                    status.set('Running    ' + last_frame)
            return
        if text.startswith('LIVE_READY') or text.startswith('DEBUG_END'):
            mode = 'play'
            status.set('Running    ' + last_frame)
            last_update = time.monotonic()
        if text.startswith('DEBUG_START'):
            mode = 'debug'
            status.set('GDB    ' + last_frame)
            root.lift()
            line.focus_set()
        for address in re.findall(r'0x[0-9a-fA-F]{5,8}\b', text) if 'in ??' in text or text.startswith(('EIP=', 'eip ')) else ():
            name = resolve(index, int(address, 16))
            if name != 'outside mapped guest symbols':
                output('  ' + address + '  ' + name + '\n')
        output(text + '\n')

    def tick():
        nonlocal partial, mode, slot
        for _ in range(100):
            try:
                chunk = events.get_nowait()
            except queue.Empty:
                break
            if chunk is None:
                mode = 'closed'
                status.set('VM closed    ' + last_frame)
                output(partial + '\nLog saved to ' + str(args.out/'console.log') + '\n')
                return
            partial += chunk.replace('\r','')
            while '\n' in partial:
                row, partial = partial.split('\n',1)
                handle(row)
            if partial.endswith('(gdb) '):
                output(partial)
                partial = ''
        if mode == 'play' and time.monotonic() - last_update > 9:
            status.set('Waiting for frames    ' + last_frame)
        for key in control.poll(proc.pid, mode in ('play', 'debug')):
            if key == '!':
                if mode == 'play':
                    pause()
                elif mode == 'debug':
                    send('\x03')
            else:
                try:
                    pad.write(key.encode('ascii'))
                except OSError:
                    status.set('Controller pipe closed')
        if slot != control.slot:
            slot = control.slot
            device.set('XInput controller ' + str(slot+1) if slot is not None else
                       'No XInput controller detected  ·  keyboard available')
        root.after(16, tick)

    root.after(16, tick)
    try:
        root.mainloop()
    finally:
        commands.put(None)
        pad.close()
        if proc.poll() is None:
            proc.terminate()
        proc.wait()


if __name__ == '__main__':
    if os.name != 'nt':
        raise SystemExit('The live launcher requires Windows and XInput.')
    options = arguments()
    print('Staging private guest in', options.out, flush=True)
    command, symbols_index = prepare(options)
    try:
        panel(options, command, symbols_index)
    finally:
        (options.out/'initrd').unlink(missing_ok=True)
