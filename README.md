<div align="center">

# Drakengard 3

### Native Windows port through static recompilation

A source-only project building toward a complete, playable PC version of **Drakengard 3**.

![Source: PlayStation 3](https://img.shields.io/badge/source-PlayStation_3-003791)
![Target: Windows x64](https://img.shields.io/badge/target-Windows_x64-0078D4)
![Game: NPUB31251 v1.01](https://img.shields.io/badge/game-NPUB31251_v1.01-6750A4)
![Stage: Active development](https://img.shields.io/badge/stage-active_development-D97706)

[Progress](#progress) &middot; [Screenshots](#rendering-progress) &middot; [Getting started](#getting-started) &middot; [Controls](#test-controls) &middot; [Contributing](#contributing)

</div>

> **Build 412 reaches the opening battle in Chapter 0 on Windows x64.**
> Zero responds to the Square attack button in the courtyard. Later chapters and a
> full playthrough still need testing.

![Zero swings her sword at a group of soldiers in the Chapter 0 courtyard, with the health bar and minimap visible](assets/screenshots/chapter-zero-combat.png)

*Chapter 0 combat · 1920×1080 · In-game HUD*

## The project

The goal is a complete, playable native Windows recompilation of **Drakengard 3**.
The project translates the PS3 executable into native code and replaces platform
services where needed, with as much native execution and as little PS3 compatibility
machinery as possible. **Windows x64 is the target platform.**

Development currently targets **NPUB31251, version 1.01**. You supply the original game
files; this repository contains the port's source, preparation tools and checks.
Generated game code and local research notes stay outside version control.

## Progress

| Area | Verified milestone | Remaining work |
| --- | --- | --- |
| Recompilation & runtime | PPU code and embedded SPU modules execute natively on Windows | Broader runtime and game compatibility |
| Intro & audio | Opening movie, subtitles and audio playback | Check later movie transitions and audio synchronization |
| Menus | Title screen, save selection, main menu and in-battle item selection | Correct menu rendering in 1080p |
| New Game | After save selection, New Game plays the story prologue and loads the courtyard | Verify later checkpoints and chapter transitions |
| Input | Keyboard controls and SDL2 gamepad input, including Switch Pro detection on Windows | Test more physical controllers in extended play |
| Combat & rendering | Enemies, sword effects, the health bar and minimap render at 1920×1080 | Improve combat frame times and check materials in later scenes |

The optional native audio decoder remains disabled by default.

## Rendering progress

**Opening movie · 1280×720**

| Zero | The dragon |
| :---: | :---: |
| ![Zero turns toward the camera, showing the flower over her eye](assets/screenshots/opening-zero.png) | ![Close-up of the white dragon's eye and horns](assets/screenshots/opening-dragon.png) |

**Save selection · 1280×720**

![All five save slots and the button prompts fit on the save selection screen](assets/screenshots/save-selection.png)

At 720p all five slots and their button prompts fit on screen. At 1080p the background
ends at 1280×720 in the upper left. Part of the logo is cut off and extra button icons appear along the bottom.

<details>
<summary>Combat with the F3 diagnostics overlay · 1920×1080</summary>

![Zero in combat with the F3 panel showing frame time and the game and window resolutions](assets/screenshots/combat-diagnostics.png)

In this capture the game rendered at 1920×1080 and the window's client area measured 1765×993.

</details>

## Getting started

**A fresh clone alone cannot build or run the game.** Building also requires your own game files and locally generated PPU/SPU sources, which are excluded from Git.

Run the environment check from PowerShell in the project root:

```powershell
.\scripts\doctor.ps1
```

Once the local tools, game tree, and generated sources are prepared:

```powershell
.\scripts\build-game.cmd
.\scripts\check-native.ps1
.\.venv\Scripts\python.exe -m unittest discover -s tests -v
```

<details>
<summary><strong>Tool preparation and executable intake</strong></summary>

```powershell
.\scripts\bootstrap.ps1
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r third_party\ps3recomp\tools\requirements.txt
.\scripts\build-spu-extension.ps1
.\scripts\build-runtime.cmd
.\scripts\check-toolchain.cmd
.\scripts\check-ghidra.ps1
.\scripts\start-ghidra.ps1
```

Bootstrap downloads official archives, records revisions and SHA-256 hashes locally, and checks published binary digests. Portable tools do not change global PATH or Java settings.

For a completed, verified game image or directory, create a fresh intake report:

```powershell
.\.venv\Scripts\python.exe scripts\inspect_input.py "PATH_TO_COMPLETED_IMAGE_OR_DIRECTORY" --download-complete --hash-all --out reports\intake-001.json
```

Intake reads metadata and hashes files. It does not extract ISO images or prove image authenticity. Recompilation needs a valid plain main ELF and the game's file tree. For your own SELF files, use RPCS3's documented extraction/decryption workflow before analyzing and lifting the executable.

RPCS3 is used locally for reference runs. Firmware, accounts, licenses, and game files are not included.

</details>

## Test controls

Tests run **hidden by default** and close automatically at the requested time limit. Use a fresh Run ID for each test:

```powershell
.\scripts\run-game.ps1 -Run keyboard-test-001 -Seconds 300 -SkipIntro -CaptureFrames -KeyboardOnly
```

Add `-Interactive` to open a visible window. Focus it before using the keyboard; **F12** closes an interactive test. Rendering stability is still being investigated, so hidden captures remain the default.

The default render resolution is **1920×1080**. Use `-VideoMode 720p` for the original resolution. The initial window fits the desktop work area. Press **F3** in the game window to hide or show the diagnostics panel. It shows guest flips per second, average frame time over the last 32 flips, total flips, the game display buffer size and the window's client size. Add `-CaptureOverlay` to include the panel in saved frames.

The original frame limit is **30 FPS**. Use `-FrameLimit 60` to test the higher engine limit. Actual performance depends on the scene. Both video settings apply to the current run.

| Keyboard | Game action |
| --- | --- |
| Enter / Esc | Start; request a cutscene skip |
| Space / Z | Cross / confirm |
| Backspace / X | Circle / back |
| Arrow keys | D-pad and left stick |
| A / S | Square / Triangle |
| Q / W | L1 / R1 |
| 1 / 2 | L2 / R2 |
| Tab | Select |

`-KeyboardOnly` selects keyboard input even when a controller is connected. On a gamepad, the bottom face button maps to Cross (confirm) and the right face button maps to Circle (back).

`-SkipIntro` (alias `-SkipMovies`) requests skips through ordinary Start presses while full-screen YUV movies are detected. It releases Start between presses and stops when movie frames stop arriving. The game decides whether a scene is skippable; menus receive no automatic confirmation presses. Engine-rendered scenes require manual input.

## Project layout

| Directory | Purpose |
| --- | --- |
| `port/` | Windows runtime, platform compatibility, rendering integration, and native checks |
| `scripts/` | Preparation, build, analysis, and bounded test runners |
| `tests/` | Portable tooling tests |
| `assets/` | Public screenshots |
| `third_party/` | External source snapshots and their licenses |

Local `input/`, `work/`, `tools/`, `build/`, `reports/`, and research notes stay outside version control. Game images, DLC, licenses, keys, memory dumps, and generated game code must remain local.

## Contributing

Focused work on native execution, rendering, platform services, input and regression
checks is welcome. For runtime reports, include the commit, game revision, reproduction
steps, first failure and relevant performance measurements. Distinguish intro, menu,
loading and gameplay results.

Changes should implement the real operation and demonstrate its failure cases.
Unsupported behavior must remain visible rather than being reported as successful
completion. Keep game files, generated game code, saves, memory dumps and raw captures
out of issues and patches.

## Source-only distribution

This repository distributes project source, tooling, tests and selected screenshots.
It includes **no game files, original executables, game licenses, keys or generated game
code**. Supply your own local inputs and keep them in ignored directories.

External source components retain their respective licenses. See the notices alongside
them, including [the ps3recomp runtime notice](port/LICENSE.ps3recomp.txt).

[GitHub repository](https://github.com/k1gs/Drakengard3Recompile) &middot; [Original GitLab repository](https://gitlab.thebakerc.at/k1gs/drakengard-recompile)

*Independent, unofficial project. Not affiliated with the game's rights holders.*
