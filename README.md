# AVOPS2

**AVOPS2** is an experimental PlayStation 2 emulator written in **C++17**, with a **Qt 6** desktop frontend. The project is under active development; compatibility, performance, and accuracy may change between commits.

<p align="center">
  <a href="https://khanhthin90-pixel.github.io/AVOPS2/"><strong>🌐 Official AVOPS2 Website</strong></a>
  ·
  <a href="https://khanhthin90-pixel.github.io/AVOPS2/downloads.html"><strong>Downloads</strong></a>
  ·
  <a href="https://github.com/khanhthin90-pixel/AVOPS2/releases"><strong>GitHub Releases</strong></a>
  ·
  <a href="https://github.com/khanhthin90-pixel/AVOPS2/issues"><strong>Issues</strong></a>
</p>

> [!WARNING]
> **This is experimental software, not a stable emulator release.** Reaching gameplay does not mean a game is fully playable. FPS, graphics, audio, and stability depend on the AVOPS2 build, BIOS, disc image, settings, and host hardware. Results in this README are test observations, not performance guarantees.

## Quick links

| Resource | Link |
|---|---|
| Official website | [khanhthin90-pixel.github.io/AVOPS2](https://khanhthin90-pixel.github.io/AVOPS2/) |
| Game compatibility overview | [Compatibility](https://khanhthin90-pixel.github.io/AVOPS2/#compatibility) |
| Individual game test reports | [Game Reports](https://khanhthin90-pixel.github.io/AVOPS2/#reports) |
| Nightly builds | [Website Downloads](https://khanhthin90-pixel.github.io/AVOPS2/downloads.html) |
| All releases and SHA-256 files | [GitHub Releases](https://github.com/khanhthin90-pixel/AVOPS2/releases) |
| Change history | [CHANGELOG.md](CHANGELOG.md) |
| Bug reports and test submissions | [GitHub Issues](https://github.com/khanhthin90-pixel/AVOPS2/issues) |
| Automated builds and checks | [GitHub Actions](https://github.com/khanhthin90-pixel/AVOPS2/actions) |
| License review | [LICENSE_AUDIT.md](LICENSE_AUDIT.md) |

## Compatibility status

The compatibility website currently contains **9 game reports**: **8 games classified as In-game** and **1 classified as Menu** (status snapshot: **2027-01-01**). No game has been verified as fully playable from beginning to end.

| Game | Status | Recorded result |
|---|---|---|
| [FIFA 13](https://khanhthin90-pixel.github.io/AVOPS2/games/fifa-13.html) | **In-game** | Gameplay reached; the latest detailed observation records approximately 7–8 FPS and substantial visual noise/corruption in cutscenes. |
| [God of War II](https://khanhthin90-pixel.github.io/AVOPS2/games/god-of-war-ii.html) | **In-game** | Gameplay reached; the report records approximately 6–10 FPS and unstable audio. |
| [Gran Turismo 4](https://khanhthin90-pixel.github.io/AVOPS2/games/gran-turismo-4.html) | **Menu** | Reaches the car-selection menu; horizontal stripes and jagged edges are visible. The emulator hangs when entering a race after pressing START. |
| [Grand Theft Auto III](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-iii.html) | **In-game** | Liberty City gameplay reached; performance and compatibility remain limited, and a complete playthrough has not been verified. |
| [Grand Theft Auto: Liberty City Stories](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-liberty-city-stories.html) | **In-game** | Gameplay reached; the current report records approximately 1–2 FPS, making controls very unresponsive. |
| [Grand Theft Auto: San Andreas](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-san-andreas.html) | **In-game** | A report dated 2027-01-01 records approximately 34–35 FPS in Las Venturas. This is a location-specific observation, not a whole-map or full-game benchmark. |
| [Grand Theft Auto: Vice City](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-vice-city.html) | **In-game** | Gameplay reached; disc startup and loading behavior still need further testing. |
| [Grand Theft Auto: Vice City Stories](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-vice-city-stories.html) | **In-game** | Gameplay reached; the reported result is approximately 10–12 FPS, with severe audio distortion. |
| [Shadow of the Colossus](https://khanhthin90-pixel.github.io/AVOPS2/games/shadow-of-the-colossus.html) | **In-game** | Gameplay reached; approximately 6–7 FPS and severe audio distortion. Graphics were reported to look generally good in the portion tested. |

The website uses these compatibility categories:

- **Playable** — supported by sufficiently strong testing evidence for gameplay; this does not automatically mean flawless.
- **In-game** — gameplay has been reached, but issues remain or a complete playthrough has not been verified.
- **Menu** — the game reaches a menu, but gameplay has not been confirmed.
- **Boot** — the game starts but has not reached a menu or gameplay.
- **Nothing** — successful startup has not been confirmed.

Open each individual report for the tested build, system configuration, evidence, known issues, and test date. Do not use a single FPS observation to infer performance in other games or across an entire game.

## Main components

| Component | Current implementation |
|---|---|
| Emotion Engine (EE) | Interpreter and x64 JIT. |
| I/O Processor (IOP) | R3000A interpreter. |
| Vector Units | VU0 interpreter; VU1 JIT. |
| Graphics Synthesizer (GS) | CPU-based Software GS with AVX2-optimized paths, plus an experimental Vulkan compute backend. |
| IPU | MPEG-1/2 video decoding. |
| SPU2 | PlayStation 2 audio emulation; audio quality and synchronization are still being developed. |
| CDVD / Disc | Disc-image reading and PS1/PS2 disc recognition; supported formats remain limited. |
| Frontend | Qt 6 Widgets and Qt Multimedia desktop application. |

Subsystem benchmark results (EE, VU, or GS) are not equivalent to in-game FPS. Real-world performance also depends on the current CPU/GPU bottleneck, scene complexity, synchronization, and the compatibility state of each game.

## Recently implemented work

### Full PS2 BIOS boot flow

- Fast Boot is **disabled by default**. The PS2 BIOS follows the full startup flow and detects inserted discs.
- PS2 discs go through the BIOS boot path, including PS2LOGO.
- When a PS1 disc is recognized, the BIOS can invoke PS1DRV. **This does not mean that PS1 games can run yet.**
- Installation data is initialized so that the BIOS does not stop at the language-selection screen in the current tested flow.
- System Configuration changes can persist across reset and disc changes within the current session, but are **not yet saved persistently to a file** when AVOPS2 exits.

### Complete BIOS startup tower option

The **Emulation → Full startup towers** option experiments with having the BIOS build the full tower field on the startup screen. The setting is stored in **avops2.ini** and takes effect after restarting the emulated machine with **F5**. Current verification covers BIOS v2.30 only; do not assume the result applies to other BIOS versions.

### Experimental PS1 path on SCPH-75000-and-later systems

Some PS2 systems from the SCPH-75000 generation onward handle PS1 software through PS1DRV and the GS rather than through a separate PS1 GPU. AVOPS2 has experimental pieces of this path:

- PS1 disc-image recognition and raw sector reading.
- IOP transition into PS1 mode when the BIOS activates PS1DRV.
- Initial handling of the GP0/GP1 command queue, DMA, and data transfer to the GS.
- A self-generated GPU test program for drawing commands and VRAM readback.

**Important limitations:** AVOPS2 does not yet have a complete PS1-style CD drive, GTE, PS1 controller support, PS1 memory cards, or PS1 audio. Therefore, **commercial PS1 games have not been confirmed to run**. This is an experimental compatibility research path, not a complete PS1 gaming feature.

## Separate PlayStation 1 emulator: AVOPSEMU_PS1

AVOPS2 is not the only PS1-related project in this development effort. **[AVOPSEMU_PS1](https://github.com/nguyenthithinhbl88-code/AVOPSEMU_PS1)** is a separate, dedicated PlayStation 1 emulator project. It has its own C++17 emulation core and desktop/CLI frontends; it is not a subsystem or renamed version of AVOPS2.

The projects have different purposes:

| Project | Purpose |
|---|---|
| [AVOPS2](https://github.com/khanhthin90-pixel/AVOPS2) | PlayStation 2 emulator, including experimental PS1DRV compatibility research for SCPH-75000-and-later PS2 systems. |
| [AVOPSEMU_PS1](https://github.com/nguyenthithinhbl88-code/AVOPSEMU_PS1) | Dedicated PlayStation 1 emulator with its own C++17 core, Windows Win32/GDI frontend, optional Qt 6 frontend, and Linux CLI target. |
| [AVOPSEMU_PS1_WEB](https://github.com/khanhthin90-pixel/AVOPSEMU_PS1_WEB) | Separate WebAssembly/browser port of AVOPSEMU_PS1. |

The upstream PS1 emulator source reached the **v79** development line on **December 16, 2026**. As of **January 2, 2027**, no newer upstream source-code commit is recorded. Its development activity has therefore been quiet for over two weeks. This is a status note based on the public commit history, not a claim that AVOPSEMU_PS1 has been discontinued. Check its own repository for its current state and [Web Port](https://avopsemu-ps1.khanhthin90.workers.dev/) for the browser build.

Do not interpret AVOPS2's experimental PS1DRV work as a replacement for AVOPSEMU_PS1, or interpret AVOPSEMU_PS1's progress as evidence that PS1 games already run in AVOPS2.

## Disc image formats and current limitations

The disc-reading path currently supports:

- **.iso**
- Raw disc images in **.bin** format
- **.cue** sheets referencing one or more data/audio tracks stored as **BINARY** files

A CUE sheet must reference every required file, and the referenced paths must be correct. Some track types and other image formats are not supported yet.

**CHD and CSO are not supported.** Renaming a file extension does not convert an image into a supported format.

Other known limitations:

- PS2 memory cards are not implemented, so game saves are not supported yet.
- Audio may stutter, distort, or play slowly when emulation cannot keep up with real time.
- Some games have rendering defects, hang during transitions, or have not progressed beyond a menu.
- Timing, DMA, CDVD, and peripheral emulation still need further work.

## Download AVOPS2

Experimental builds are published at:

- **[GitHub Releases](https://github.com/khanhthin90-pixel/AVOPS2/releases)**
- **[AVOPS2 website Downloads page](https://khanhthin90-pixel.github.io/AVOPS2/downloads.html)**

Nightly builds are published as two separate Windows x64 packages:

| Package | Graphics backend | Requirement |
|---|---|---|
| **Software GS Nightly** | CPU-based Software GS | Does not require Vulkan. |
| **Vulkan GS Nightly** | Experimental Vulkan GS backend | Requires a Vulkan-capable GPU and a working Vulkan driver/runtime. |

The two packages are built independently from the same source commit when their respective Nightly workflows run. Each package includes a **.sha256** file for integrity verification. Nightly builds are **development pre-releases**, not stable releases.

**Release packages do not include a PlayStation 2 BIOS or game disc images.** Users must provide BIOS and disc images they are legally entitled to use. Do not upload BIOS, ISO, or game files to public Issues, Pull Requests, or repositories.

## System requirements

### Running the Windows builds

- Windows x64 is the target platform for current Nightly packages.
- An x86-64 CPU.
- A compatible PS2 BIOS; AVOPS2 does not distribute BIOS files.
- For the Vulkan package: a Vulkan-capable GPU and a working driver/runtime.

A minimum CPU/GPU/RAM configuration has not been established for all games. Actual speed varies substantially by game and scene.

### Building from source

- C++17.
- CMake 3.16 or later.
- **Visual Studio 2026 (Visual Studio 18)** with the **Desktop development with C++** workload, MSVC x64 tools, and the Windows SDK.
- **Qt 6.8.3** x64, including Qt Widgets and Qt Multimedia.
- **Vulkan SDK 1.4.309.0** and **glslangValidator** when building the Vulkan backend.

The official Windows workflows currently use the **Visual Studio 18 2026** generator. Do not downgrade the project's generator to Visual Studio 2022.

## Build on Windows

### Quick method: chay.bat

The script searches for tools already installed on the machine (Qt 6, a compatible MSVC or MinGW toolchain, CMake, and Ninja), configures the project, builds it, deploys the Qt runtime, and launches AVOPS2. It **does not download or install** missing tools.

Open Command Prompt in the repository directory:

    git clone https://github.com/khanhthin90-pixel/AVOPS2.git
    cd AVOPS2
    chay.bat

If the script fails, inspect **chay_log.txt** in the repository directory and check which Qt/compiler paths were detected.

To build and launch with Vulkan GS, use **chay_vulkan.bat** after installing the Vulkan SDK and ensuring the Vulkan backend can be built:

    chay_vulkan.bat

### Manual build with Visual Studio 2026

Set **QTDIR** to the Qt 6.8.3 x64 installation containing **lib\cmake\Qt6** and **bin\windeployqt.exe**. Then run the following commands from a **Developer Command Prompt for VS 2026**:

    set "QTDIR=C:\Qt\6.8.3\<your-msvc-x64-kit>"

    cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DCMAKE_PREFIX_PATH="%QTDIR%" -DAVOPS2_QT=ON -DAVOPS2_VULKAN=OFF
    cmake --build build --config Release --parallel
    ctest --test-dir build -C Release --output-on-failure

    set "PATH=%QTDIR%\bin;%PATH%"
    build\Release\AVOPS2.exe

To build Vulkan, install the Vulkan SDK, ensure that the **VULKAN_SDK** environment variable is set and **glslangValidator** runs successfully, then configure with:

    cmake -S . -B build-vulkan -G "Visual Studio 18 2026" -A x64 -DCMAKE_PREFIX_PATH="%QTDIR%" -DAVOPS2_QT=ON -DAVOPS2_VULKAN=ON
    cmake --build build-vulkan --config Release --parallel
    ctest --test-dir build-vulkan -C Release --output-on-failure

Vulkan tests require an available Vulkan device/driver. On runners without a usable GPU or driver, some graphics tests may be marked **Skipped**. This does not replace testing Vulkan on real GPU hardware.

## Running a game

1. Launch **AVOPS2.exe**.
2. Place a PS2 BIOS file next to **AVOPS2.exe**, or select the BIOS in the application.
3. Press **Ctrl+O** to open an **.iso**, **.bin**, or **.cue** image. You can also drag a disc image into the window.
4. Fast Boot is disabled by default, so the BIOS follows the full startup flow. The **Fast Boot Disc** option remains available in the Emulation menu for testing.

If a game stops at a cutscene, you can try the **Skip FMV** option. This is a temporary testing workaround, not a compatibility fix.

## Controls

| PS2 controller | Keyboard |
|---|---|
| D-pad | Arrow keys |
| X, O, Square, Triangle | Z, X, A, S |
| L1, R1, L2, R2 | Q, W, E, R |
| L3, R3 | C, V |
| Start, Select | Enter, Backspace |
| Left analog stick | I, J, K, L |
| Right analog stick | Numpad 8, 4, 5, 6 |

XInput controllers are supported.

| Key | Function |
|---|---|
| F2 | Pause / resume |
| F3 | Toggle Debug Console |
| F4 | Toggle speed limiter |
| F5 | Restart the emulated machine |
| F6 | Cycle GS thread count |
| F7 | Toggle VU1 flag hack |
| F8 | Toggle EE JIT |
| Shift+F8 | Toggle VU1 JIT |
| F9 | Capture the current GS state for debugging |
| F11 | Toggle fullscreen |
| F12 | Take a screenshot |
| Ctrl+M | Toggle audio |
| Ctrl+O | Open a game disc image |

## Testing and GitHub Actions

The repository includes automated workflows for builds, validation, releases, and the website:

- **Software GS Nightly** — builds Windows x64 with Vulkan disabled, runs CTest, and creates the Software GS Nightly package.
- **Vulkan GS Nightly** — separately builds the Vulkan backend, runs CTest, and creates the Vulkan Nightly package.
- **Vulkan Regression Test** — checks Vulkan rendering against the corresponding regression tests.
- **BIOS Visual Regression** — checks BIOS frames using a BIOS supplied from a private repository; the BIOS is not stored in the public repository.
- **Compatibility Website** — generates the compatibility table and Downloads/History pages from repository data.
- **Website Quality Guard** — validates HTML, internal links, anchors, assets, and metadata.
- **Pages Live Verification** — verifies that the public website matches the deployed build manifest.
- **Game Report Intake** — validates game-report Issues and opens a draft Pull Request when the submitted data passes validation.
- **Release Automation** — validates release packages and checksums, then updates the website's release data.

See the current run status on [GitHub Actions](https://github.com/khanhthin90-pixel/AVOPS2/actions). A successful workflow confirms only the checks defined by that workflow; it does not prove that every game runs perfectly.

## Submitting a compatibility report

Use the **AVOPS2 Game Compatibility Report** form in [GitHub Issues](https://github.com/khanhthin90-pixel/AVOPS2/issues). For a useful and reproducible report, include:

- Game title and serial/product code, if known.
- The AVOPS2 build or commit being tested.
- BIOS model/version (information only; **do not attach the BIOS file**).
- CPU, GPU, Windows version, and Software GS/Vulkan backend.
- Reproduction steps, tested scene, measured FPS if available, graphics/audio issues, and relevant logs or screenshots.

The workflow processes Issues that use the correct form and pass validation. It then creates a draft Pull Request for maintainer review. A report appears on the website only after its Pull Request has been reviewed and merged; opening an Issue does not publish a report automatically.

**Do not submit** BIOS images, ISO images, BIN/CUE files containing game data, ROMs, or copyrighted material that you are not authorized to distribute.

## Source tree

| Path | Description |
|---|---|
| src/ee.cpp, src/jit.cpp | EE and x64 JIT |
| src/iop.cpp, src/bus.cpp | IOP, bus, DMA, SIF, and timers |
| src/vu.cpp, src/vu_jit.inl | VU0/VU1 |
| src/gs.cpp, src/gs_jit.cpp | Software GS and GS JIT |
| src/vk/ | Vulkan GS backend and compute shader |
| src/ipu.cpp, src/ipu_vlc.hpp | IPU and MPEG decoding |
| src/spu2.cpp, src/cdvd.cpp, src/disc.cpp | Audio and disc subsystems |
| src/pgpu.cpp | Experimental PS1DRV graphics path for SCPH-75000-and-later PS2 systems |
| src/app/ | Shared emulation session |
| src/qt/ | Qt 6 frontend |
| tests/ | Unit tests and JIT, GS, disc, and subsystem tests |
| .github/workflows/ | Automated builds, tests, releases, and website workflows |
| games/ | Per-game compatibility report pages |

## License and code provenance

The repository contains a [LICENSE](LICENSE) file with the MIT License text. However, **MIT has not yet been confirmed as the appropriate license for every item in the repository**. Code provenance, data tables, constants, and referenced components are still being reviewed.

See [LICENSE_AUDIT.md](LICENSE_AUDIT.md) for the review scope, items that still need provenance checks, and remaining work. Public visibility of a repository does not automatically establish that every item in it can be redistributed under MIT.

## References

- [CHANGELOG.md](CHANGELOG.md) — chronological development notes.
- [BIOS Visual Regression](docs/BIOS_VISUAL_REGRESSION.md) — BIOS visual test setup and verification policy.
- [ps2tek](https://israpps.github.io/ps2tek/) — PlayStation 2 technical documentation.
- [PCSX2](https://github.com/PCSX2/pcsx2) — reference documentation and code for hardware research; AVOPS2 does not claim source-code compatibility with PCSX2.
- ISO/IEC 13818-2 — MPEG-2 video standard.

---

**AVOPS2 is still under development.** Follow the [official website](https://khanhthin90-pixel.github.io/AVOPS2/), [CHANGELOG](CHANGELOG.md), [Compatibility Reports](https://khanhthin90-pixel.github.io/AVOPS2/#compatibility), and [GitHub Releases](https://github.com/khanhthin90-pixel/AVOPS2/releases) for updates.
