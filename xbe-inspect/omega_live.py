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

from omega_lines import lines
from omega_vm import GDB, overlay, runtime
from omega_probe import stage
from symbolize import symbols, resolve

DEBUG = GDB.split('tbreak xbe::resolve_kernel_imports')[0] + r"""
set editing off
set style enabled off
set width 0
set print thread-events off
handle SIGTRAP nostop noprint pass
define omega-step
    set scheduler-locking on
    handle SIGTRAP stop print nopass
    stepi
    handle SIGTRAP nostop noprint pass
    set scheduler-locking off
end
set $omega_armed = 0
define omega-arm
    set scheduler-locking on
    handle SIGTRAP stop print nopass
    set $omega_armed = 1
    handle SIGSEGV stop print pass
end
define omega-disarm
    set scheduler-locking off
    handle SIGTRAP nostop noprint pass
    set $omega_armed = 0
    handle SIGSEGV nostop noprint pass
end
define hook-stop
    if $omega_armed && $_thread != 0 && $_siginfo.si_signo == 11
        printf "FAULT EIP=0x%x address=%p\n", $pc, $_siginfo._sifields._sigfault.si_addr
        bt 16
        info threads
        omega-pc
        x/16wx $esp
    end
end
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
tail -n 64 /tmp/errors
"""

def terminal_fault(out, index, rows):
    """Decode only the fatal loader path. Routine MMIO stops are not crashes."""
    log = out / 'console.log'
    if not log.exists():
        return
    _, marker, tail = log.read_text(errors='replace').rpartition('[CRASH] SIGSEGV address=')
    if not marker:
        return
    def values(name):
        return [int(x, 16) for x in re.findall(r'^' + name + r'=(0x[0-9a-fA-F]+)$', tail, re.M)]
    def frame(pc):
        return dict(pc=hex(pc), symbol=resolve(index, pc), line=rows.get(pc))
    if not values('EIP'):
        return
    pc = values('EIP')[0]
    stack = values('STACK')
    report = dict(address=tail.splitlines()[0], fault=frame(pc),
                  frame_pointer_candidates=[frame(v) for v in values('EBP_RETURN')],
                  stack=[hex(v) for v in stack])
    # Beta 2 forward REP MOVSL has saved EBP, EBX, EDI, ESI before the return address.
    if pc == 0x9dba36 and resolve(index, pc).startswith('_memmove+0x66 ') and len(stack) == 8:
        report['copy'] = dict(caller_return=frame(stack[4]), destination=hex(stack[5]),
                              source=hex(stack[6]), length=stack[7])
    (out/'terminal-fault.json').write_text(json.dumps(report, indent=2))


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
    if report['missing']:
        raise ValueError(f"Missing guest imports: {report['missing']}")
    hdd = out/'hdd'
    image = (hdd/'E/Apps/KodiOmega/default.xbe').read_bytes()
    index = symbols(image, args.pe.read_bytes(), args.map)
    args.rows = {}
    for obj, source in args.lines:
        args.rows.update(lines(obj, source, image, index))
    binding = ','.join(f'{pc:x}' for pc in bindings(index))
    report.update(runtime=sums, live_input=binding)
    (out/'session.json').write_text(json.dumps(report, indent=2))
    command = LIVE.replace('@BINDING@', binding)
    if args.memory_samples:
        command = 'export XXCL_LIVE_MEMORY=1\n' + command
    if args.calibrate_clock:
        command = 'export XXCL_LIVE_PLL=1\n' + command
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


def arguments(exercise=False):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--calibrate-clock', action='store_true',
                   help='Experimental northbridge clock derived from the VM TSC')
    p.add_argument('--memory-samples', action='store_true',
                   help='Periodically report XXCL memory estimates during live input polling')
    if exercise:
        p.add_argument('--cycles', type=int, default=1)
        p.add_argument('--read-watch', action='store_true')
        p.add_argument('--window', action='store_true')
        p.add_argument('--idle-wake', action='store_true',
                       help='Wait for visible dimming and verify the first Down only wakes Home')
        p.add_argument('--browse', action='store_true',
                       help='Exercise Photos and Watch dialogs with synthetic input')
        mode = p.add_mutually_exclusive_group()
        mode.add_argument('--navigation-only', action='store_true',
                          help='End after the last return to Play without injecting a fault')
        mode.add_argument('--terminal-test', action='store_true',
                          help='Detach before the deliberate key fault to test loader reporting')
        mode.add_argument('--copy-test', action='store_true',
                          help='Test detached fault reporting during a disposable Beta 2 copy')
    p.add_argument('zip', type=Path)
    p.add_argument('sha256')
    p.add_argument('out', type=Path)
    for k in ('runtime', 'qemu', 'pe', 'map'):
        p.add_argument('--'+k, type=Path, required=True)
    p.add_argument('--lines', action='append', nargs=2, default=[], metavar=('OBJECT', 'SOURCE'))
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
        keyboard = {key for vk, key in KEYS.items()
                    if active and self.user.GetAsyncKeyState(vk) & 0x8001}
        self.sources = {key: ('both' if key in held and key in keyboard else
                              'XInput' if key in held else 'keyboard') for key in held | keyboard}
        held.update(keyboard)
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
    def record_input(event, **details):
        with (args.out/'input.jsonl').open('a', encoding='utf-8') as log:
            log.write(json.dumps(dict(time=time.monotonic(), event=event,
                                      slot=control.slot, **details)) + '\n')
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
        if action in ('line', 'break-line'):
            found = [a for a, (file, n, _) in args.rows.items() if param == f'{file}:{n}']
            for a in sorted(found):
                output(f'{a:#x} {args.rows[a][2]}\n')
            if not found:
                output('No verified line for ' + param + '\n')
                return
            if action == 'line':
                return
            command = f'break *{min(found):#x}'
        if command in ('si', 'stepi'):
            command = 'omega-step'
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
                            ('Step', lambda: issue('omega-step')), ('Interrupt', lambda: send('\x03') if mode == 'debug' else None)]:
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
        for address in re.findall(r'0x[0-9a-fA-F]{5,8}\b', text) if 'in ??' in text or 'EIP=' in text or text.startswith(('eip ', '=> ')) else ():
            name = resolve(index, int(address, 16))
            if name != 'outside mapped guest symbols':
                row = args.rows.get(int(address,16))
                if row:
                    name += f' ~ {row[0]}:{row[1]} {row[2]}'
                resolved = '  ' + address + '  ' + name + '\n'
                output(resolved)
                with (args.out/'symbols.log').open('a', encoding='utf-8') as log_file:
                    log_file.write(resolved)
        output(text + '\n')

    def tick():
        nonlocal partial, mode, slot
        for _ in range(100):
            try:
                chunk = events.get_nowait()
            except queue.Empty:
                break
            if chunk is None:
                terminal_fault(args.out, index, args.rows)
                mode = 'closed'
                status.set(('Fatal guest fault · terminal-fault.json    ' if
                            (args.out/'terminal-fault.json').exists() else 'VM closed    ') + last_frame)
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
        keys = control.poll(proc.pid, mode in ('play', 'debug'))
        if slot != control.slot:
            record_input('slot', previous=slot)
        for key in keys:
            if key == '!':
                if mode == 'play':
                    pause()
                elif mode == 'debug':
                    send('\x03')
            else:
                try:
                    pad.write(key.encode('ascii'))
                    record_input('sent', key=key, source=control.sources[key])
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
