# Debugging XODK titles and Kodi Omega

This branch targets original Xbox homebrew. Use a disposable Linux x86-64 environment with i386 support. Only execute trusted guest code. XXCL runs it with the user's permissions. Neither the virtual HDD nor the headless runner provides isolation. Keep logs, games, profile data, symbols and dumps private.

## Windows and disposable Linux VM

Use Python 3.10+, QEMU x86-64 and the linux-test-runtime artifact from a trusted push to codex/kodi-xodk. Download the matching artifact into an empty folder. After expiry, rerun the workflow for that commit. The SHA256SUMS file checks integrity only. QEMU supplies an offline Linux machine with no persistent disk. Inside it, XXCL loads the unmodified 32-bit XBE into its own process and supplies kernel exports. Software CPU translation on Windows makes timings unsuitable for benchmarking.

From the checkout root in PowerShell, supply your own private paths, independently recorded ZIP digest and a new output folder for each invocation.

```powershell
gh run download $RunId -R ZacharyLeahan/xxcl-bin -n linux-test-runtime -D $Runtime
$opts = @('--runtime', $Runtime, '--qemu', $QemuExe, '--pe', $PE, '--map', $MapFile)
python -B xbe-inspect/omega_vm.py $Zip $Sha256 ./window-test @opts --break-at _SDL_CreateWindow
python -B xbe-inspect/omega_vm.py $Zip $Sha256 ./main-test @opts --break-at _main --interactive
python -B xbe-inspect/omega_vm.py $Zip $Sha256 ./startup-test @opts
python -B xbe-inspect/omega_vm.py $Zip $Sha256 ./later-test @opts --flip 5 --reference $HomePng
```

Use the PE before conversion and the LLD map from that same link. Without symbols omit both options and use `--break-at entry` or a hexadecimal address such as `--break-at 0x123456`. The runner stops in the loader after mapping the XBE, then installs the temporary guest breakpoint. Batch success at a breakpoint only confirms that instruction was reached. Inspect console.log for registers and instructions and report.json for symbol offsets. The output folder contains a full private copy of the staged title. Only the temporary VM sees guest writes.

In interactive mode try `omega-pc`, `p/x $pc`, `omega-threads`, `x/12wx $esp`, `continue` and `quit`. Ctrl+J sends a line feed if Enter is ignored. The interactive terminal is unrecorded and its exit status describes QEMU. Native source files are absent from the image. GDB may report missing source files or incomplete thread support. XXCL handles deliberate SIGSEGV faults. GDB can intercept graphics MMIO single-step SIGTRAP events later in startup. Use the plain startup probe for that path.

## Live Windows window, controller and GDB

Use the same variables as above, including the matching PE and linker map. Install Python with Tk, the QEMU Windows build with the SDL display backend and a matching live-enabled linux-test-runtime from this branch. The VM requires the standard VGA device at PCI slot 2. Keep the launcher running.

```powershell
python -B xbe-inspect/omega_live.py $Zip $Sha256 ./live-001 @opts
```

The SDL window shows the guest framebuffer. Click it to give Kodi focus. A second window shows the input device, frame and draw counts, a debugger console and a command line. It can take a while to reach Home under software CPU translation. Closing the debugger panel ends the VM and discards guest changes. Closing the SDL window also ends the VM. Session details and the private console log remain in the output directory.

| Function | Windows XInput | Keyboard |
|---|---|---|
| Move | D-pad or left stick | Arrows |
| Select / back | A / B | Enter / Backspace or Escape |
| X / Y | X / Y | X / Y |
| White / black | Left / right bumper | Q / E |
| Start / back button | Start / View | Space / Tab |

The launcher polls for one XInput controller, including after startup. Only the focused Kodi window receives gameplay input. Navigation repeats while held. If Windows only shows a paired device, check the panel for an active XInput slot. The bridge sends digital presses over a separate local named pipe. It redirects one verified i386 call from CInputManager::Process to an XXCL input provider in the mapped copy, builds CKey with Kodi's own constructor and leaves action handling to Kodi. This bypasses guest USB and the physical joystick sampler. It cannot test actual Xbox USB behavior, analog pressure, rumble or hold durations. The on-disk XBE, ZIP and ordinary probes stay unchanged.

1. At Home, use F12 in the Kodi window or **Pause / attach** in the panel. Wait for the GDB prompt.
2. Use **Threads**, `thread N`, **Registers** or `omega-threads`. The initial thread may be in the Linux host loop. The panel resolves guest PCs against your map.
3. Use **Next key**, refocus Kodi, then press Down. The temporary breakpoint stops in Kodi's OnKey handler. Inspect the registers and disassembly.
4. **Resume / detach** returns to normal navigation and clears temporary debugger state. Use this button to finish the session with GDB. The live configuration passes single-step traps to the MMIO handler and restores normal trap handling before detaching.

Use `symbol OnKey` to list linker names, `break-at NAME` with a unique name, `continue` to run to a breakpoint and `resolve 0xADDRESS` to translate a guest PC. The command field also accepts GDB commands. The linker map provides function offsets, not source lines. No remote debugger port is exposed. This mode is for trusted local debugging and has no certification timeout. Rendering errors, stalls and crashes are possible. A paused guest can queue input, so release controls before resuming.

## Inspecting rendered frames

Without a breakpoint the VM waits up to 90 guest seconds for the first nonblack guest frame at or beyond the requested flip. The default is 1, which can be the splash. The runner stops XXCL after capture and saves guest.bmp, console.log and report.json. Exit 137 with stopped_after_capture indicates an intentional capture stop. An unmarked 137, missing image, GPU block, crash or firmware exit fails the probe. Check captured_flip because the display thread can skip intermediate frames.

Use a later flip and a private reference from the same build and startup state. The optional --reference comparison needs Pillow. It resizes the reference to the captured dimensions and writes difference.png. The default --max-mae 8 bounds mean absolute RGB error on a scale from 0 to 255. Inspect menu lettering, highlight, icons and background visually too. A small missing label may barely change the full-screen mean. A passing capture only covers the time up to that frame.

On a stalled draw inspect the [DRAW] lines for the first rejected primitive, attributes, texture format and sample vertex data. The [NV2A] lines show the blocked GET and queued methods. The reader stops at the fault without skipping unknown commands. These traces and the frames can contain private data.

The CLI and STI handlers skip privileged operations without implementing interrupt exclusion. Omega HDD mode uses a KSEG0 mirror for contiguous memory so FIFO jumps agree with the physical allocation. The software renderer supports selected 2D draw formats. It does not implement arbitrary NV2A shaders.

## Build

In addition to the dependencies in the repository README install the **32-bit** OpenSSL development library (on Ubuntu, libssl-dev:i386). Use the CI workflow as a reference for the SDL2 headers. For the optional image comparison install Pillow.

```sh
cmake -S xbe-inspect -B xbe-inspect/build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build xbe-inspect/build -j4
SDL_VIDEODRIVER=dummy ctest --test-dir xbe-inspect/build --output-on-failure
```

The loader test generates an original XBE with the same 105 import numbers as the Omega Beta 2 sample. It creates a worker thread, checks TLS and an atomic increment, queries memory, prints a marker and exits. It does not execute all 105 imports. The first-frame test uses a separate synthetic NV2A program.

## Check a private build

Run from the repository root. Set ZIP, SHA256 and OUT to your local archive, independently pinned digest and a new output directory outside the repository. The Python-only step also works on Windows. It reads a retail XBE import table and compares it against the source registration table. Rebuild before comparing the compiled resolver.

```sh
python3 xbe-inspect/omega_probe.py "$ZIP" "$SHA256" "$OUT"
./xxcl "$OUT/hdd/E/Apps/KodiOmega/default.xbe" --check-imports
```

A missing export gives exit code 2. No missing exports means every number has a registration. It says nothing about the fidelity of a handler.

For a headless trial use another fresh output directory and a matching known-good SD reference frame. The comparison resizes both images to 640 by 480, rejects flat images and reports mean absolute RGB error. The default cutoff is 8. Review the actual frame and the difference image. Different flip numbers may correspond to different parts of startup.

```sh
python3 xbe-inspect/omega_probe.py "$ZIP" "$SHA256" "$OUT-run" --run --seconds 90 --flip 120 --reference "$HOME_FRAME"
```

The runner stops its child at the time limit. Inspect report.json and private.log for crashes, the time limit, GPU errors and recorded calls. An image alone cannot establish an interactive Home, playback or stability. XXCL_TRACE_KERNEL logs instrumented kernel calls. XXCL_TRACE_MEMORY samples page accounting on MmQueryStatistics. The last recorded ordinal on a crash is process-wide and can belong to a different thread.

## Interactive debugging

```sh
HDD="$OUT/hdd"
gdb -x xbe-inspect/omega.gdb --args xbe-inspect/build/xbe-inspect "$HDD/E/Apps/KodiOmega/default.xbe" --omega-hdd --hdd-root "$HDD" --run
```

Run with `run`, then use `omega-threads`, `omega-pc` and `continue`. MMIO faults normally go to the XXCL handler. Switch to `handle SIGSEGV stop print pass` to stop on every fault. Keep the original pre-conversion PE and the matching LLD linker map together. Add `-map:omega.map` to the existing LLD link command and preserve the output filename. A changed name can change the linked code. For retail XODK PE32 images with a fixed base, resolve hexadecimal guest PCs with

```sh
python3 xbe-inspect/symbolize.py "$HDD/E/Apps/KodiOmega/default.xbe" "$PE" "$MAP" 0x9a9e30
```

This checks the base, entry point and raw .text bytes against the PE. It reports the nearest preceding symbol with an offset, which may include padding. Supply the map from that exact link. It cannot authenticate an unrelated map or infer source lines without debug information.

## Current limits

- The virtual NIC reports offline. No network transport, USB controller or audible output is provided by these additions.
- The virtual SMC models LED state and fixed temperature samples. User DWORD settings live only for the current process. Shutdown exits the guest host process without affecting the machine.
- Memory reporting estimates a 64 MiB budget using image, tracked VM, pool and contiguous allocations. The cap is checked on VM commits. Independent pool and device allocations can exceed it. Host stacks and caches are not stock Xbox accounting. QueryVirtualMemory describes tracked reservations. This cannot certify stock RAM performance or prove a leak.
- File information writes support position and EOF. C, D and E use the virtual filesystem. The HDD option identifies the test title as E:\Apps\KodiOmega\default.xbe.
- The timing and synchronization model lacks alertable APC delivery. Formatted output uses host libc. SHA-1 uses an inline OpenSSL state, and HMAC takes up to 64 key bytes.
- Real Kodi boot, game launch, controller input, frame parity and media playback require independent verification. Keep xemu and physical hardware as references.

## Windows debugging and controlled faults

Run the same command as omega_live.py with optional repeated `--lines OBJECT SOURCE` arguments. Use trusted i386 Clang CodeView objects compiled with the same optimized flags plus `-gline-tables-only -gcodeview`. This does not require relinking. The line reader checks the source MD5 in the object and matches the function name and non-relocation code bytes against the staged XBE. It skips unsupported fixups. The result is an estimate for matching instruction addresses. Relocations, optimized code, inlining and local variables cannot be reconstructed fully.

- Use `line InputManager.cpp:132` to list addresses. `break-line InputManager.cpp:132` sets the first matching address. Use `break *0xADDRESS` for a specific instruction. GDB output is saved privately in console.log, with recognized symbol and line annotations in symbols.log.
- On an ordinary guest instruction use **Step** or `omega-step`. This locks scheduling while GDB owns SIGTRAP, then restores XXCL trap handling. Avoid stepping through MMIO writes, which need XXCL single-step traps. Inspect the stack with `x/16wx $esp`, `bt 16`, `info threads` or `omega-threads`.
- At an isolated guest breakpoint use `omega-arm` to lock scheduling and catch SIGSEGV on the selected thread. GDB prints fault context, guest backtrace, threads, instructions and stack memory automatically. `omega-disarm` restores scheduling and normal XXCL signal processing. Do not leave this on for regular operation. Other threads cannot make progress and normal MMIO or privileged instructions can stop execution.
- For a destructive test in a fresh disposable VM, substitute `omega_exercise.py` for `omega_live.py` with the same arguments, a fresh output folder and Pillow. This is specific to the tested Omega Beta 2 prologue and ABI. It uses synthetic pad presses and verifies the menu highlight, saves three VGA frames, breaks in OnKey, reads threads and memory, steps two instructions, then deliberately clears the key reference in guest RAM. With the input sidecar it first stops at the faulting source line. A passing test requires the expected invalid read at address 4, OnKey+0x12, and the Process caller. Inspect fault.json and console.log. No modified XBE is written.

### Repeatable navigation and fault evidence

Always use a new output directory. The Windows exercise works on the disposable guest. Choose a test explicitly.

- Use --navigation-only --cycles 3 for repeated Play / Watch checks. The bounded test stops the VM after capture. It does not exercise a clean application exit.
- Add --browse for the Photos and Watch browsers, or --idle-wake to wait for dimming before navigation. The first Down must wake Play. Use --memory-samples for input-pump snapshots of the estimated guest memory budget. Polling stops if that thread is blocked.
- Use --read-watch with the verified InputManager lines for the controlled key read test. --terminal-test detaches GDB immediately before the key fault. --copy-test checks the Beta 2 forward copy return slot and arguments against GDB before deliberately clearing ESI. Without a mode the historical exercise injects the key fault.
- A fatal SIGSEGV with the new runtime produces terminal-fault.json. Candidate frame-pointer returns can omit optimized frames. For the matched forward copy only, the caller and original arguments come from the saved stack words at ESP+16 through ESP+28. Keep logs private.
- Use --calibrate-clock on the live VM for an experimental TSC-based northbridge frequency. Compare the logged frequency and elapsed time against a control without that flag. This affects XODK performance-counter conversion and does not emulate every Xbox clock.
- The Windows launcher records XInput slot transitions and sends in input.jsonl. Source "both" is ambiguous. Confirm the effect in the guest window. The live bridge does not exercise the Xbox USB stack.
