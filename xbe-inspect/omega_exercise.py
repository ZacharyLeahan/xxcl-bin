"""Exercise the Windows live VM against a private release in isolated RAM."""
import json
import queue
import re
import threading
import time

from omega_live import arguments, prepare, launch, pad_pipe, stream, resolve, terminal_fault


def settled_capture(capture, advance, fingerprint, attempts=5):
    """Require unchanged pixels across guest heartbeats, not just a host exit."""
    if attempts < 2:
        raise ValueError('At least two captures required')
    previous = fingerprint(capture(1))
    for attempt in range(2, attempts+1):
        advance()
        frame = capture(attempt)
        current = fingerprint(frame)
        if current == previous:
            return frame
        previous = current
    raise RuntimeError('Menu did not settle after '+str(attempts)+' captures')


def wait_new_frame(wait, after):
    deadline = time.monotonic()+30
    while True:
        remaining = deadline-time.monotonic()
        if remaining <= 0:
            raise RuntimeError('No new guest frame before settled capture')
        frame = int(wait(r'FRAME [0-9]+0 [0-9]+\s',remaining).split()[-2])
        if frame > after:
            return frame


def require_menu_highlight(name, play, watch):
    if (watch-play if name.startswith('watch') else play-watch) < 60:
        raise RuntimeError('Unexpected menu highlight '+name)


def run(args):
    from PIL import Image, ImageStat

    if args.browse and not args.navigation_only:
        raise ValueError('Use --navigation-only for browsing')
    if (args.navigation_only or args.copy_test) and args.read_watch:
        raise ValueError('Read watch requires a debugging session')
    if args.terminal_test and not args.lines:
        raise ValueError('Terminal test requires --lines')
    if args.cycles < 1 or (args.read_watch and not args.lines):
        raise ValueError('Positive --cycles required and --read-watch needs --lines')
    cmd, index = prepare(args)
    args.owns_initrd = True
    key, = [a for a, (name, _) in index[2].items() if name == '__ZN13CInputManager5OnKeyERK4CKey']
    cmd[cmd.index('stdio')] = 'mon:stdio'
    if not args.window:
        cmd[cmd.index('sdl')] = 'none'
    proc = launch(cmd, args.out)
    events = queue.Queue()
    reader = threading.Thread(target=stream, args=(proc, args.out, events), daemon=True)
    reader.start()
    buf = ''
    latest_frame = 0
    def wait(pattern, seconds=120):
        nonlocal buf, latest_frame
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            match = re.search(pattern, buf)
            if match:
                msg, buf = buf[:match.end()], buf[match.end():]
                latest_frame = max([latest_frame]+[int(n) for n in re.findall(r'FRAME (\d+) \d+',msg)])
                return msg
            try:
                data = events.get(timeout=.5)
            except queue.Empty:
                continue
            if data is None:
                break
            buf += data
        raise RuntimeError('Expected ' + pattern + ', last output ' + buf[-350:])

    def send(line):
        for b in line.encode():
            proc.stdin.write(bytes([b]))
            time.sleep(.025)

    def gdb(command):
        send(command+'\n')
        reply = wait(r'\(gdb\) ')
        print(command,reply[-400:],flush=True)
        return reply

    def shot(name, check=True, settle=False):
        def capture(attempt):
            snapshot = name+'-settle'+str(attempt) if settle else name
            send('\x01c')
            wait(r'\(qemu\) ')
            send('screendump '+snapshot+'.ppm\n')
            time.sleep(.7)
            send('\x01c')
            time.sleep(.35)
            if not (args.out/(snapshot+'.ppm')).is_file():
                raise RuntimeError('Missing frame '+snapshot)
            with Image.open(args.out/(snapshot+'.ppm')) as image:
                frame = image.convert('RGB')
            if frame.size != (720, 480):
                raise RuntimeError('Bad image dimensions')
            frame.save(args.out/(snapshot+'.png'))
            return frame

        def fingerprint(frame):
            masked = frame.copy()
            masked.paste(0, (600, 0, 720, 40))
            return masked.tobytes()

        def advance():
            nonlocal buf
            # Ignore complete markers already buffered during the screenshot.
            # Every retry must see a later guest frame, not a stale heartbeat.
            while True:
                try:
                    data = events.get_nowait()
                except queue.Empty:
                    break
                if data is None:
                    raise RuntimeError('Guest ended before settled capture')
                buf += data
            after = max([latest_frame]+[int(n) for n in re.findall(r'FRAME (\d+) \d+',buf)])
            return wait_new_frame(wait, after)

        frame = settled_capture(capture, advance, fingerprint) if settle else capture(1)
        play, watch = [frame.getpixel((135,y))[1] for y in (96,128)]
        if check:
            require_menu_highlight(name, play, watch)
        frame.save(args.out/(name+'.png'))
        if settle:
            frame.save(args.out/(name+'.ppm'))
        return ImageStat.Stat(frame.convert('L')).mean[0]

    try:
        with pad_pipe(cmd, proc) as pad:
            start = time.monotonic()
            wait('FRAME 10 ',180)
            times = [(10, time.monotonic() - start)]
            baseline = shot('home', settle=not args.browse)
            if args.idle_wake:
                samples = []
                deadline = time.monotonic()+480
                while time.monotonic() < deadline:
                    frame = wait(r'FRAME [0-9]+0 [0-9]+\s',60)
                    if samples and time.monotonic()-start-samples[-1][0] < 15:
                        continue
                    flip = int(frame.split()[-2])
                    luma = shot('idle'+str(flip), False)
                    samples.append((time.monotonic()-start, flip, luma))
                    (args.out/'idle.json').write_text(json.dumps(samples,indent=2))
                    if luma < .35*baseline:
                        break
                else:
                    raise RuntimeError('No visible dimming in 480 wall seconds')
                pad.write(b'd')
                wait('PAD d 271')
                wait(r'FRAME [0-9]+0 [0-9]+\s')
                if abs(shot('woken')-baseline) > 1:
                    raise RuntimeError('Unexpected brightness after wake')
            for cycle in range(args.cycles):
                if args.browse:
                    for step, button in enumerate('dddabuuabu',1):
                        pad.write(button.encode())
                        wait(f'PAD {button} '+str(dict(d=271,u=270,a=256,b=257)[button]))
                        frame=wait(r'FRAME [0-9]+0 [0-9]+\s')
                        times.append((int(frame.split()[-2]),time.monotonic()-start))
                        if step in (4,8,10):
                            shot({4:'photos',8:'movies',10:'return'}[step]+str(cycle+1),step==10)
                        (args.out/'timings.json').write_text(json.dumps(times,indent=2))
                    continue
                for button, code, name in [('d', 271, 'watch'), ('u', 270, 'back')]:
                    pad.write(button.encode())
                    wait(f'PAD {button} {code}')
                    # During startup frames 11 and 12 can still be transitioning.
                    # Use the next regular ten-frame heartbeat after input ack.
                    frame = wait(r'FRAME [0-9]+0 [0-9]+\s')
                    times.append((int(frame.split()[-2]), time.monotonic() - start))
                    shot(name + (str(cycle+1) if cycle else ''), settle=True)
                    (args.out/'timings.json').write_text(json.dumps(times,indent=2))
            if args.navigation_only:
                return
            send('!')
            wait(r'\(gdb\) ')
            gdb('info threads')
            if args.copy_test:
                pc = 0x9dba36
                if not resolve(index, pc).startswith('_memmove+0x66 '):
                    raise RuntimeError('Unexpected Beta 2 mapping')
                # Allow the renderer and guest workers to make progress until
                # GDB stops the copy. Locking on attach can strand a waiter.
                gdb(f'tbreak *{pc:#x} if $ecx != 0')
                send('signal 0\n')
                wait('hit Temporary breakpoint',45)
                wait(r'\(gdb\) ')
                gdb('set scheduler-locking on')
                gdb('info registers')
                gdb('x/8wx $esp')
                gdb('bt 5')
                expected = gdb('printf "COPY %x %x %x %x\\n", *(unsigned*)($esp+16), *(unsigned*)($esp+20), *(unsigned*)($esp+24), *(unsigned*)($esp+28)')
                match = re.search(r'COPY ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+)', expected)
                if not match:
                    raise RuntimeError('No copy arguments')
                gdb('set $esi = 0')
                send('resume\n')
                wait('XXCL_DONE',90)
                terminal_fault(args.out,index,args.rows)
                captured = json.loads((args.out/'terminal-fault.json').read_text())
                copy = captured['copy']
                actual = (int(copy['caller_return']['pc'],16), int(copy['destination'],16),
                          int(copy['source'],16), copy['length'])
                if int(captured['address'],16) or actual != tuple(int(x,16) for x in match.groups()):
                    raise RuntimeError('Detached copy evidence differs from GDB')
                return
            gdb(f'tbreak *{key:#x}')
            send('signal 0\n')
            wait('Continuing')
            pad.write(b'd')
            wait('hit Temporary breakpoint')
            wait(r'\(gdb\) ')
            gdb('omega-pc')
            gdb('x/8wx $esp')
            for target in (key+1, key+3):
                reply = gdb('omega-step')
                if f'0x{target:08x}' not in reply:
                    raise RuntimeError(reply)
            gdb('bt 12')
            if args.rows:
                row = args.rows.get(key+0x12)
                if not row or row[:2] != ('InputManager.cpp', 132):
                    raise RuntimeError('Missing expected line for input fault')
                gdb('set scheduler-locking on')
                gdb('handle SIGTRAP stop print nopass')
                gdb(f'tbreak *{key+0x12:#x}')
                stop = gdb('continue')
                if f'0x{key+0x12:08x}' not in stop:
                    raise RuntimeError('Missing source breakpoint')
                if args.read_watch:
                    reply = gdb('rwatch -location *(unsigned int*)($edi+4)')
                    if 'Hardware read watchpoint' not in reply:
                        raise RuntimeError(reply)
                    stop = gdb('continue')
                    if 'Hardware read watchpoint' not in stop:
                        raise RuntimeError(stop)
                    gdb('delete breakpoints')
                    gdb(f'set $pc = {key+0x12:#x}')
                gdb('set $edi = 0')
            if args.terminal_test:
                send('resume\n')
                wait('XXCL_DONE',90)
                terminal_fault(args.out,index,args.rows)
                captured = json.loads((args.out/'terminal-fault.json').read_text())
                if (captured['fault']['pc'] != hex(key+0x12) or int(captured['address'],16) != 4
                        or not captured['frame_pointer_candidates']
                        or 'Process' not in captured['frame_pointer_candidates'][0]['symbol']):
                    raise RuntimeError('Unexpected detached fault report')
                return
            gdb('omega-arm')
            if not args.rows:
                gdb('set *(unsigned int*)($ebp+8) = 0')
            fault = gdb('continue')
            match = re.search(r'FAULT EIP=(0x[0-9a-f]+) address=0x4\b', fault)
            if not match or int(match[1],16) != key+0x12:
                raise RuntimeError('Unexpected fault ' + fault[:500])
            frames = [int(pc,16) for pc in re.findall(r'#\d+ +0x([0-9a-f]+) in', fault) if int(pc,16)]
            report = [dict(pc=hex(pc), symbol=resolve(index,pc), line=args.rows.get(pc)) for pc in frames]
            if len(report) < 2 or 'Process' not in report[1]['symbol']:
                raise RuntimeError('Missing caller')
            (args.out/'fault.json').write_text(json.dumps(report,indent=2))
            print(report)
    finally:
        proc.kill()
        proc.wait()
        reader.join(5)
        terminal_fault(args.out,index,args.rows)
        if args.navigation_only and (args.out/'terminal-fault.json').exists():
            raise RuntimeError('Guest crashed during navigation. See terminal-fault.json')


if __name__ == '__main__':
    options = arguments(exercise=True)
    if options.out.exists():
        raise FileExistsError(options.out)
    try:
        run(options)
    finally:
        if getattr(options, 'owns_initrd', False):
            (options.out/'initrd').unlink(missing_ok=True)
