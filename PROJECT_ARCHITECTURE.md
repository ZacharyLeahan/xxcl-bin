# XXCL architecture

XXCL runs trusted i386 XBE machine code in the host process. Kernel exports implement selected Xbox services. Devices consume the guest's own MMIO writes and memory structures. There is no sandbox. The VFS root only controls paths resolved through the file services.

## Build and ownership

`xxcl_core` is a C++20 static library shared by the executable and the contract tests. It owns the loader, kernel and devices. The executable adds the main loop and SDL2 renderer. CMake lists sources explicitly and applies the i386 ABI, four-byte caller stack realignment, frame pointers and large-file support consistently to all consumers.

| Module under `xbe-inspect/src` | Responsibility |
| --- | --- |
| `xbe.cpp`, `loader.cpp` | Check file ranges, map the image, install fault handlers, enter guest code |
| `kernel.cpp`, `kernel/exports.cpp` | Bind data and callable imports, collect diagnostics, stop on unimplemented calls |
| `kernel/kpcr.cpp`, `ps.cpp`, `handles.cpp` | Thread identity, TLS, lifetime and shared kernel handles |
| `kernel/dispatcher.cpp`, `nt_time.cpp`, `critical_section.cpp`, `unwind.cpp` | Events, timers, interrupts, deferred callbacks, clocks, synchronization and limited x86 termination handling |
| `kernel/vfs.cpp`, `io.cpp`, `device_io.cpp` | Path resolution, files, directories, volumes and device requests |
| `kernel/mm.cpp`, `virtual_memory.cpp`, `physical_memory.cpp`, `guest_dma_memory.cpp` | Allocations, virtual memory, physical translation and shared CPU/GPU mappings |
| `kernel/hal.cpp`, `mmio.cpp` | Device apertures, register side effects and interrupt status |
| `kernel/apu*.cpp` | Audio register queues, scatter/gather DMA and DSP execution |
| `kernel/nv2a.cpp`, `nv2a_pfifo.hpp`, `nv2a_graphics.cpp` | Per-channel submission, RAMHT, DMA objects, graphics state and frame ownership |
| `kernel/nv2a_raster.cpp`, `nv2a_texture.cpp`, `nv2a_blit.cpp` | Software drawing, texture sampling and rectangular transfers |
| `main.cpp`, `video/window.cpp` | Device and display scheduling, SDL events, presentation, diagnostics and readback |

## Native execution

The parser uses the [XBE header layout](https://xbdev.net/fileformats/xbe/NonOfficialXBEFileFormat.pdf). It checks the section and import ranges before binding addresses. Only the file-backed part of each section supplies code or imports. The loader reserves the declared image address without replacing existing mappings. Unimplemented imports have per-ordinal diagnostic stubs made executable after construction. The image itself still uses writable executable pages for native compatibility.

The [Xbox kernel declarations](https://github.com/XboxDev/nxdk/blob/master/lib/xboxkrnl/xboxkrnl.h) define guest layouts and calling conventions. An export may designate a variable, a stdcall function or a fastcall function. Keep argument widths, stack cleanup and register usage explicit. Each guest pthread installs an FS descriptor for its KPCR. The host keeps GS. The guest's stack metadata and TLS have separate backing from the actual pthread stack. A bootstrap thread and a system thread use the same setup. The creating thread attempts to pin guest execution to one CPU after launching the two device workers.

Handle closure releases one reference. Running threads and object references may outlive a handle. Suspension uses a signal and futex and is best-effort during host calls. The dispatcher models notification and synchronization events, one-shot and periodic timers, a bounded DPC queue drain and callbacks at the relevant thread-local IRQL. A monotonic counter drives elapsed time. Calendar conversions use 100 ns intervals since 1601 UTC. SEH support covers a validated stack chain for [termination handlers](https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-rtlunwind). Nonlocal continuations and collided unwinds are unsupported.

## Files and memory

The VFS resolves drive letters, symbolic links and device paths. The default HDD root is `./hdd`. The DVD can have an independent read-only root. File services own directory cursors, create dispositions, offsets and completion events. Volume queries model 16 KiB HDD allocation units. Device-specific requests belong in the relevant backend. Use a temporary HDD for integration runs.

A shared memory file backs the low 64 MiB cached and uncached mirrors. The upper DMA range reserves available 1 MiB chunks across all required aliases before SDL and guest thread startup. A host library may occupy a candidate chunk under ASLR. Such chunks remain unavailable. Allocators activate only requested pages. Device code resolves guest ranges through the registration service. GPU DMA borrows mappings under a registration lock for one packet. It never retains raw pointers to guest allocations across submissions. Virtual reservations, commits, decommits and releases are tracked separately.

## Video path

1. The guest writes a pushbuffer, RAMIN and USER DMA registers. The worker synchronizes the selected channel and decodes a bounded number of packets per pass.
2. RAMHT resolves handles within the active channel. DMA object permissions, alignment, ranges and packet completeness are checked. Method words are copied before any operation that might alias the pushbuffer. A rejected operation leaves GET at its header.
3. Each channel owns its graphics registers, inline vertices, flip indices and pending surface. A clear validates both targets before writing either. Supported linear surfaces include R5G6B5, X8/A8R8G8B8, Z16 and Z24S8. Drawing is a limited pretransformed path for rectangular primitives with texture sampling, modulation, component masks, tests and selected blending.
4. Sampling covers base-level swizzled or pitched 32-bit color, [DXT1](https://learn.microsoft.com/en-us/windows/win32/direct3d9/opaque-and-1-bit-alpha-textures), [DXT3 and DXT5](https://learn.microsoft.com/en-us/windows/win32/direct3d9/textures-with-alpha-channels). Pitched textures use texel coordinates. The other formats use normalized coordinates. Arbitrary vertex programs, combiners, lighting, mip selection and indexed 3D geometry are outside this path.
5. A flip copies the pending surface to an owned ARGB snapshot. Single-buffer clients can publish on completion of a submission. Vblank releases flip stalls. The worker exchanges only the latest completed image with the main thread. SDL performs upload, presentation and optional readback before the diagnostic overlay. Host FPS and guest flips measure different work.

The [NV2A method definitions](https://github.com/XboxDev/nxdk/blob/master/lib/pbkit/nv_regs.h) are a reference for register values. Several state setters only retain their values. A successful register write alone does not establish that a draw mode is supported.

## Audio and MMIO

The loader traps writes to selected protected pages and single-steps the original instruction. Keep signal handlers free of locks, allocation and device callbacks into guest code. The APU consumes queued writes outside the handler. SGE paths validate the descriptor window and pages before copying. The GP DSP bootstraps from guest scratch data. Live changes to the SGE limit allow a pending DMA to retry. Its frame budget approximates 32 samples at 48 kHz and is not cycle accurate. Use the [DSP56300 manual](https://www.nxp.com/docs/en/reference-manual/DSP56300FM.pdf) for opcode behavior. A completed startup wait does not establish audio output.

## Verification

See [README](README.md) for build and launch commands and [STATUS](STATUS.md) for the current integration boundary. Tests use constructed memory, original guest instructions and temporary files. Keep game data, extracted buffers and generated XBE images out of Git.

| Test (`xbe-inspect/tests`) | Covers |
| --- | --- |
| `kernel_runtime_tests` | Threads, handles, dispatcher objects, time and unwinding |
| `memory_contract_tests`, `physical_memory_contract_tests` | Virtual and physical memory services, DMA mappings |
| `io_contract_tests`, `vfs_contract_tests` | Path resolution, file and device requests |
| `mmio_contract_tests` | Trapped register writes and interrupt status |
| `apu_contract_tests`, `apu_dsp_contract_tests`, `apu_dsp_dma_contract_tests` | APU queues, DSP opcodes and SGE DMA |
| `nv2a_contract_tests`, `nv2a_graphics_tests` | PFIFO, RAMHT, DMA objects, clears, drawing and textures |
| `first_frame.py` | Generated XBE end to end: native CPU, DMA, PFIFO, graphics, SDL presentation and pixel readback |
| `loader_contract.py` | Retail and debug headers, large import tables, malformed sections |

C++ tests link `xxcl_core` directly. The Python tests run only when CMake finds Python 3. Add new contract tests to the test list in `xbe-inspect/CMakeLists.txt`.

## Repository hygiene

Only source, tests and documentation are tracked. Local debugging scratch, build trees, virtual HDD contents and captures are ignored. The project is source-available under the terms in [LICENSE](LICENSE). Contribution rules are in [CONTRIBUTING.md](CONTRIBUTING.md).
