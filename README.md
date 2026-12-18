# XXCL — Xbox Compatibility Layer

[![CI](https://github.com/hakankayaci-smilegames/xxcl-bin/actions/workflows/ci.yml/badge.svg)](https://github.com/hakankayaci-smilegames/xxcl-bin/actions/workflows/ci.yml)

**English** · [Türkçe](docs/README.tr.md)

XXCL is an experimental compatibility layer that runs original Xbox executables (XBE) on Linux. Instead of emulating the CPU, it runs the 32-bit x86 guest code natively, implements Xbox kernel exports on top of Linux services, and models the memory-mapped hardware (NV2A GPU, APU and its DSP) in software.

> **Only run XBE files you trust.** Guest code runs inside the XXCL process with your user permissions. A separate virtual HDD keeps saves apart but is **not** a sandbox.

## XODK and Kodi debugging fork

See the [Omega debugging guide](xbe-inspect/OMEGA.md) for the private ZIP probe, i386 OpenSSL dependency, import coverage, GDB commands, memory traces, guest symbol lookup and current limitations. The status below describes upstream.

## Status

As of December 2026, a retail title (*Sega GT 2002*, PAL) boots from an extracted DVD directory through its publisher logos, the Sofdec/ADX splash and the full-motion intro video, and reaches the 640 × 480 **PRESS START BUTTON** title screen. Every frame is produced by the game's own NV2A command stream and presented through SDL2.

| Area | State |
| --- | --- |
| XBE loading, kernel imports, threads, events, timers | Working for the tested paths |
| File system (HDD, DVD, devices) | Working |
| NV2A: PFIFO, RAMHT, DMA, clears, 2D/pretransformed draws, DXT textures | Working |
| NV2A: general 3D (vertex programs, indexed geometry, lighting) | Not yet |
| APU / GP DSP | Boots past startup, no audible output yet |
| USB controller input | Next task |

Details, measurements and known issues: [STATUS.md](STATUS.md) (Turkish).

## Requirements

- Linux on x86-64 with 32-bit program support
- A multilib C++20 compiler (GCC or Clang)
- CMake 3.13 or newer
- 32-bit SDL2 development files
- Python 3 (optional, enables the end-to-end tests)

## Build and test

```bash
cmake -S xbe-inspect -B xbe-inspect/build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build xbe-inspect/build -j"$(nproc)"
ctest --test-dir xbe-inspect/build --output-on-failure
```

## Usage

The `./xxcl` script runs `xbe-inspect/build/xbe-inspect`. Without `--run` it only prints the XBE header.

### Try it without game files

```bash
python3 xbe-inspect/tests/first_frame.py --write xbe-inspect/build/night-watch.xbe
./xxcl xbe-inspect/build/night-watch.xbe --run --hdd-root "$(mktemp -d)"
```

*Night Watch* is a self-made test XBE. Its own x86 code sets up RAMHT, DMA and FIFO registers and draws coloured rectangles with NV2A clear commands. `ctest -R first_frame` runs it headless and checks all 640 × 480 pixels read back from SDL.

### Run a game you own

```bash
XBE="/path/to/game/default.xbe"
./xxcl "$XBE" --run --dvd-root "$(dirname "$XBE")" --hdd-root "$(mktemp -d)"
```

| Option | Meaning |
| --- | --- |
| `--run` | Execute the XBE (otherwise only inspect it) |
| `--dvd-root DIR` | Read-only root of the `D:` drive. Defaults to `D` inside the HDD root |
| `--hdd-root DIR` | Root for saves and settings. Defaults to `./hdd`. Use a fresh directory for tests |

Press **F1** to toggle the diagnostics overlay (host FPS and guest `flips`). Unsupported GPU methods stop at their GET position and unimplemented kernel calls are reported by name and ordinal.

### Environment variables

| Variable | Effect |
| --- | --- |
| `XXCL_TRACE_GPU=1` | Detailed PFIFO/method trace |
| `XXCL_TRACE_APU=1` | Log APU MMIO writes |
| `XXCL_CAPTURE_FRAME=file.bmp` | Save one presented frame as BMP |
| `XXCL_CAPTURE_FLIP=N` | Capture no earlier than guest flip N |
| `XXCL_CAPTURE_DRAW=N` | Capture no earlier than N completed draws |
| `XXCL_CAPTURE_NONBLACK=1` | Skip all-black frames |
| `SDL_VIDEODRIVER=dummy` | Run headless |

Capturing happens before the overlay is drawn and does not stop execution.

## Repository layout

| Path | Contents |
| --- | --- |
| `xxcl` | Launcher script |
| `xbe-inspect/src` | XBE parser, loader, kernel exports and device models |
| `xbe-inspect/tests` | Contract tests and generated-XBE end-to-end tests |
| `docs/` | Turkish README, design specs and implementation plans |
| [PROJECT_ARCHITECTURE.md](PROJECT_ARCHITECTURE.md) | Module boundaries and execution model |
| [SESSION_HANDOFF.md](SESSION_HANDOFF.md) | Reproduction steps, next tasks and invariants |
| [STATUS.md](STATUS.md) | Progress log and open issues |

## Contributing

Pull requests and forks are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) first. In short: no game files, no per-game hacks, and every behaviour change comes with a test.

## License

Copyright (c) 2026 Hakan Kayacı (Smile Games).

XXCL is free software, licensed under the [GNU General Public License v3.0](LICENSE). You may use, study, modify and redistribute it, as long as any distributed version, modified or not, is also released under GPL-3.0 with its source code.

No game files, BIOS or kernel images are included. XXCL is not affiliated with or endorsed by Microsoft, Sega or any game publisher. Xbox is a trademark of Microsoft.
