# AVOPS2

**Version: 0.7 (Experiment)**

**An experimental PlayStation 2 emulator developed from scratch in C++17, with a Qt 6 desktop interface.**

- **Official website:** https://khanhthin90-pixel.github.io/AVOPS2/
- **GitHub repository:** https://github.com/khanhthin90-pixel/AVOPS2
- **Development status:** Experimental · In development · No stable release

AVOPS2 is an independent PS2 emulation project. It is **not a PCSX2 fork**. Public hardware documentation and other emulator implementations may be consulted as technical references when investigating hardware behavior. See [License and source provenance](#license-and-source-provenance) and [LICENSE_AUDIT.md](LICENSE_AUDIT.md) for the current licensing review.

> **Testing disclaimer:** Compatibility and performance figures in this README are developer-reported observations, not independent certification. Results vary with the game scene, build configuration, graphics backend, and host computer. Reaching a menu or gameplay does not mean that a game is fully playable or free of bugs.

## Compatibility

Each tested title has its own report page with the observed status, known issues, and investigation notes.

| Game | Current observed status | Known issues and notes | Detailed report |
|---|---|---|---|
| Grand Theft Auto III | **In-game** | Gameplay reached; performance and graphics are not yet consistent. | [GTA III report](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-iii.html) |
| Grand Theft Auto: Vice City | **In-game** | Gameplay reached; low/variable performance and remaining graphics issues. | [Vice City report](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-vice-city.html) |
| Grand Theft Auto: San Andreas | **In-game** | Gameplay demonstration available; performance and graphics remain experimental. | [San Andreas report](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-san-andreas.html) |
| FIFA 13 | **In-game** | Approximately 7–8 FPS in one observed test; unstable performance and severe visual corruption, especially in cutscenes. | [FIFA 13 report](https://khanhthin90-pixel.github.io/AVOPS2/games/fifa-13.html) |
| Grand Theft Auto: Liberty City Stories | **In-game** | Approximately 1–2 FPS in one observed test; far too slow for practical play. | [Liberty City Stories report](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-liberty-city-stories.html) |
| Gran Turismo 4 | **Menu** | Reaches the car-selection menu; starting a race currently hangs. Visual artifacts remain. | [Gran Turismo 4 report](https://khanhthin90-pixel.github.io/AVOPS2/games/gran-turismo-4.html) |

### Performance test notes

An earlier test of GTA III, Vice City, and San Andreas was performed on Windows 11 with an Intel Core i3-N305 CPU and integrated Intel UHD Graphics. The developer observed approximately **12–14 FPS** in the tested scenes, with lighter scenes reaching around **20 FPS**. These are historical observations, not guaranteed performance figures for the current build or other computers.

The FIFA 13 and Liberty City Stories figures are separate observations and should not be compared as if they were measured under identical conditions. Gran Turismo 4 is explicitly listed as **Menu**, not In-game: reaching car selection is not the same as successfully entering a race.

## Implemented components

The emulator core and Qt desktop front end are separate CMake targets. The core can also be built without Qt for headless tests and command-line tools.

| Component | Current implementation |
|---|---|
| Emotion Engine (EE) | R5900 interpreter and x64 dynamic recompiler (JIT) |
| I/O Processor (IOP) | R3000A interpreter |
| Vector Units | VU0 interpreter; VU1 x64 JIT |
| Graphics Synthesizer (GS) | Software rasterizer, AVX2 rasterizer JIT, and experimental Vulkan compute backend |
| Image Processing Unit (IPU) | MPEG-1/2 decoding, IPU command handling, and DMA channels 3/4 |
| Sound Processor Unit 2 (SPU2) | Audio synthesis and Qt audio output |
| CD/DVD (CDVD) | Disc-image loading and ISO9660 file lookup |
| System interconnect | DMA, SIF, timers, interrupts, and controller input |
| Desktop interface | Qt 6 Widgets and Multimedia |

### CPU emulation and JIT

- The EE has an interpreter and an x64 JIT recompiler. The JIT can be disabled for comparison and troubleshooting.
- VU0 currently uses the interpreter.
- VU1 has an x64 recompiler. A differential test compares interpreter and JIT results across generated microprograms.
- The software GS includes an AVX2 rasterizer JIT for supported operations. Systems without AVX2 use the C++ path.
- JIT microbenchmark results measure individual workloads; they are not equivalent to whole-game FPS.

### Graphics backends

**Software GS**
- CPU-based rendering with an AVX2 JIT path for supported raster operations.
- The number of GS worker threads can be changed at runtime with F6.
- Some drawing operations still use the C++ fallback.

**Vulkan GS**
- Experimental compute-based renderer, enabled at build time when the Vulkan SDK and glslangValidator are available.
- Can be selected at runtime with chay_vulkan.bat or the AVOPS2_GS environment variable.
- Vulkan is optional. Builds without Vulkan support use the software GS.
- The Vulkan path is under development; it is not guaranteed to be faster or more accurate on every GPU.

### IPU and video decoding

The IPU implementation includes the BCLR, IDEC, BDEC, VDEC, FDEC, SETIQ, SETVQ, CSC, PACK, and SETTH commands, IPU command/control/bit-pointer registers, input/output FIFOs, and DMA channels 3 and 4.

MPEG-1/2 video decoding is implemented, but hardware timing is simplified. If a game has problems during a movie sequence, the Skip video option may be useful as a diagnostic workaround; it is not a general compatibility fix.

### CD/DVD image support

The current file picker accepts:
- ISO images
- BIN images
- CUE files

PS1 discs, CHD, and CSO are not currently supported.

## Requirements

The following describes the intended Windows desktop build environment:

- 64-bit Windows and an x86-64 CPU.
- Visual Studio 2022 with Desktop development with C++, MSVC x64 tools, and the Windows SDK.
- CMake and Ninja.
- Qt 6, 64-bit MSVC kit, including Widgets and Multimedia.
- Vulkan SDK and a Vulkan-capable GPU, only if you want to build and test the experimental Vulkan backend.
- A legally obtained 4 MB PlayStation 2 BIOS image. AVOPS2 does not distribute BIOS files or game images.

AVX2 is used by the optimized software GS path when available. JIT and optimized paths depend on host CPU capabilities; unsupported systems should use the available fallback paths.

## Build on Windows

Install the prerequisites above, then clone the repository:

~~~cmd
git clone https://github.com/khanhthin90-pixel/AVOPS2.git
cd AVOPS2
~~~

### Automatic build

Run:

~~~cmd
chay.bat
~~~

The script searches for supported tools already installed on the computer, configures CMake, builds AVOPS2, deploys the Qt runtime files, and launches the application. It does not download or install development tools. If the build fails, check chay_log.txt.

To request the experimental Vulkan build, run:

~~~cmd
chay_vulkan.bat
~~~

### Manual MSVC build

Open **x64 Native Tools Command Prompt for VS 2022**. Adjust the Qt path and version to match your installation:

~~~cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:\Qt\6.x.x\msvc2022_64
cmake --build build --parallel
ctest --test-dir build --output-on-failure
windeployqt --release --compiler-runtime build\AVOPS2.exe
build\AVOPS2.exe
~~~

If CMake does not find Qt, verify CMAKE_PREFIX_PATH and make sure the Qt kit matches the selected compiler. The executable is not produced when the Qt front end is unavailable; the core and headless test targets can still be configured separately.

### Profile-Guided Optimization (PGO)

build_pgo.bat requests the PGO build mode supported by the build script. PGO is experimental and requires a supported MSVC/Ninja/Qt setup. A useful profile must be generated by running representative workloads with the instrumented build before using it for the optimized build. Synthetic microbenchmarks alone do not establish that a game will run faster.

## Running games

1. Start AVOPS2.
2. Select a PS2 BIOS image from the BIOS menu, or place a compatible BIOS file next to the executable.
3. Press **Ctrl+O** or use the menu to select a supported ISO, BIN, or CUE disc image.
4. Use the game screen to control the emulated console.

The BIOS is not included. You must provide your own legally obtained BIOS image. Do not upload BIOS files, game images, or memory-card dumps to the repository or issue tracker.

If a game stalls during a video sequence, **Emulation → Skip video** can be tried as a diagnostic workaround. Some games may require fast boot to be disabled to test the normal BIOS boot path.

## Controls

| PS2 controller | Keyboard |
|---|---|
| D-pad | Arrow keys |
| Cross, Circle, Square, Triangle | Z, X, A, S |
| L1, R1, L2, R2 | Q, W, E, R |
| L3, R3 | C, V |
| Start, Select | Enter, Backspace |
| Left analog stick | I, J, K, L |
| Right analog stick | Numpad 8, 4, 5, 6 |

XInput controllers are supported on Windows.

### Keyboard shortcuts

| Key | Action |
|---|---|
| F2 | Pause/resume emulation |
| F3 | Show/hide debug console |
| F4 | Toggle speed limiter |
| F5 | Reset emulation |
| F6 | Cycle GS worker-thread count |
| F7 | Toggle VU1 flag hack |
| F8 | Toggle EE JIT |
| Shift+F8 | Toggle VU1 JIT |
| F9 | Capture the current GS state for debugging |
| F11 | Toggle fullscreen |
| F12 | Save screenshot |
| Ctrl+O | Open a disc image |

The GS thread count and JIT switches are diagnostic/performance controls. Changing them may affect speed or compatibility.

## Tests and benchmarks

The CMake project defines tests for:
- Core unit behavior
- EE JIT differential behavior
- VU interpreter/JIT differential behavior
- Session behavior
- GS JIT differential behavior
- IPU behavior
- Image stretching
- Vulkan GS comparison and asynchronous Vulkan rendering

Run the available tests with:

~~~cmd
ctest --test-dir build --output-on-failure
~~~

The Vulkan tests use CTest's skip return code when a usable Vulkan environment is unavailable. A skipped Vulkan test is not a passing Vulkan rendering comparison.

Benchmarks such as ee_bench and gs_vk_bench measure selected synthetic workloads. They should not be presented as game performance results. For meaningful comparisons, use the same build configuration, hardware, game scene, and settings; repeat runs and compare medians.

## Repository layout

- src/ee.cpp, src/jit.cpp — EE interpreter and JIT.
- src/iop.cpp — IOP R3000A interpreter.
- src/bus.cpp — DMA, SIF, timers, interrupts, and controller-related system behavior.
- src/vu.cpp, src/vu_jit.inl — VU execution and VU1 JIT.
- src/gs.cpp, src/gs_jit.cpp — software GS and rasterizer JIT.
- src/vk/ — experimental Vulkan GS backend.
- src/ipu.cpp — IPU and MPEG-1/2 decoding.
- src/spu2.cpp — SPU2 audio.
- src/cdvd.cpp — CD/DVD image handling.
- src/app/ — front-end-independent emulation session.
- src/qt/ — Qt desktop interface.
- tests/ — unit, differential, rendering, and subsystem tests.

## Known limitations

AVOPS2 is early-stage software. Current limitations include:

- Performance is too low or inconsistent for many games.
- Audio may stutter or sound distorted when emulation cannot maintain real-time speed.
- Text and font rendering may show broken glyphs, missing details, or other inaccuracies. The exact causes are still under investigation; CLUT handling and texture-coordinate rounding have been considered as hypotheses, not confirmed root causes.
- Other graphics inaccuracies remain and are being investigated title by title.
- Hardware timing is incomplete or simplified in several subsystems, including DMA, CDVD, and IPU.
- Memory cards, controller vibration, a second controller, and other console features are not yet fully implemented.

## Development priorities

The main priority is improving accuracy and performance without introducing regressions.

**Graphics Synthesizer**
- Expand JIT coverage for rendering operations that still use the C++ fallback.
- Optimize small primitives and texture handling.
- Measure multithreaded rendering on multi-core systems before changing defaults.
- Continue Vulkan development and compare it against the software renderer on real hardware.

**Vector Units**
- Investigate a VU0 JIT.
- Improve VU1 generated code and XGKICK data transfer.
- Expand differential testing with real-game workloads.

**EE and system components**
- Translate more EE instructions directly in the JIT.
- Reduce memory access and DMA overhead.
- Validate PGO with representative gameplay, not only synthetic benchmarks.
- Improve timing accuracy and subsystem synchronization.

Changes should be evaluated with repeatable tests and comparable game scenes. An optimization is not considered successful solely because a microbenchmark improves.

## Reporting bugs

Open a [GitHub Issue](https://github.com/khanhthin90-pixel/AVOPS2/issues) and include:

- Game title and region/serial, if known.
- CPU, GPU, Windows version, and build configuration.
- Graphics backend (software or Vulkan).
- Steps to reproduce the issue.
- Relevant logs and screenshots.

**Do not attach BIOS files, ISO/BIN/CUE game images, copyrighted game data, or private memory-card data.**

## License and source provenance

The repository currently contains a [LICENSE](LICENSE) file with the MIT License text. However, **the applicability of that license to every file and asset in the repository has not yet been fully verified**. Source provenance, shared hardware tables, and referenced components are still being reviewed.

A source-text/token comparison was previously performed on selected EE, VU/VIF, VU JIT, GS, SPU2, and IPU files against PCSX2. That limited screening did not identify long verbatim implementation passages in the checked pairs, but it is not proof that every implementation is independently authored or free of derivative-work concerns. Shared constants and tables require attribution and provenance review; some VLC table origins still need investigation.

See [LICENSE_AUDIT.md](LICENSE_AUDIT.md) for the scope and status of that review. Public availability of this repository should not be interpreted as confirmation that every file is cleared for redistribution under MIT.

## References

- [PS2Tek hardware documentation](https://israpps.github.io/ps2tek/)
- [PCSX2](https://github.com/PCSX2/pcsx2) — consulted as a technical reference for understanding PS2 hardware behavior; AVOPS2 is not based on the PCSX2 codebase.
- ISO/IEC 13818-2 — MPEG-2 video standard.

See [CHANGELOG.md](CHANGELOG.md) for development history.
