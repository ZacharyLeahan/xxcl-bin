# Debugging XODK titles and Kodi Omega

This branch targets original Xbox homebrew. Use a disposable Linux x86-64 environment with i386 support. Only execute trusted guest code. XXCL runs it with the user's permissions. Neither the virtual HDD nor the headless runner provides isolation. Keep logs, games, profile data, symbols and dumps private.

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
