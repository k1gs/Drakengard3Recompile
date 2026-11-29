<a name="the-project"></a>

<div align="center">

# Drakengard 3

We're porting the PlayStation 3 version of *Drakengard 3* to Windows x64 using
static recompilation and Direct3D 12.

[Screenshots](#screenshots) &middot; [Getting started](#getting-started) &middot; [Running the game](#running-the-game) &middot; [Controls](#controls) &middot; [Contributing](#contributing)

</div>

<a name="progress"></a>
<a name="rendering-progress"></a>

## Screenshots

![Zero swings her sword at the soldiers surrounding her in the courtyard](assets/screenshots/chapter-zero-combat.png)

*The courtyard fight in Chapter 0 · 1920×1080*

**Opening movie · 1280×720**

| Zero | The dragon |
| :---: | :---: |
| ![Zero turns toward the camera, showing the flower over her eye](assets/screenshots/opening-zero.png) | ![Close-up of the white dragon's eye and horns](assets/screenshots/opening-dragon.png) |

**Save selection · 1280×720**

![Five save slots over the Drakengard 3 logo](assets/screenshots/save-selection.png)

At 1080p, the save menu cuts off part of the logo and shows extra button icons.
Use `-VideoMode 720p` for the layout pictured here.

<details>
<summary>Combat with the F3 overlay · 1920×1080</summary>

![The F3 panel shows frame rate, frame time and resolution during a fight](assets/screenshots/combat-diagnostics.png)

</details>

## Getting started

You'll need your own copy of the PS3 game (**NPUB31251, version 1.01**).
The build uses the extracted game files, a decrypted main executable (ELF) and
the PPU and SPU sources generated from your copy.

Open PowerShell in the project folder and check which tools are installed.

```powershell
.\scripts\doctor.ps1
```

<details>
<summary>Set up the tools and prepare your copy of the game</summary>

Download the tools and install the Python dependencies.

```powershell
.\scripts\bootstrap.ps1
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r third_party\ps3recomp\tools\requirements.txt
.\scripts\build-spu-extension.ps1
.\scripts\build-runtime.cmd
.\scripts\check-toolchain.cmd
.\scripts\check-ghidra.ps1
```

To record the metadata and SHA-256 hashes for a complete game image or folder,
replace the example path with the path to your copy.

```powershell
.\.venv\Scripts\python.exe scripts\inspect_input.py "path\to\your\game" --download-complete --hash-all --out reports\intake-001.json
```

Use RPCS3 to decrypt the executable from your copy. To open Ghidra for a closer
look at the game code, run `.\scripts\start-ghidra.ps1`.

</details>

Once the game files and generated sources are in place, build the port and run its tests.

```powershell
.\scripts\build-game.cmd
.\scripts\check-native.ps1
.\.venv\Scripts\python.exe -m unittest discover -s tests -v
```

## Running the game

This opens a game window for five minutes.

```powershell
$sessionName = Get-Date -Format 'yyyyMMdd-HHmmss'
$env:PORT_AUDIO_DECODER_NATIVE = '0'
.\scripts\run-game.ps1 -Run $sessionName -Seconds 300 -Interactive
```

The game defaults to **1920×1080** and the original **30 FPS** cap. Pass
`-FrameLimit 60` to raise the cap for a session. **F3** shows or hides frame rate,
frame time and resolution. **F12** closes the game while its window has focus.

For a background run, omit `-Interactive`. Add `-CaptureFrames` to save screenshots
or `-CaptureOverlay` to save them with the F3 panel.

<a name="test-controls"></a>

## Controls

Click the game window to use the keyboard. Add `-KeyboardOnly` to ignore a connected
controller. The gamepad layout puts Cross (confirm) on the bottom face button
and Circle (back) on the right.

| Keyboard | Game action |
| --- | --- |
| Enter / Esc | Start / skip cutscene |
| Space / Z | Cross / confirm |
| Backspace / X | Circle / back |
| Arrow keys | D-pad and left stick |
| A / S | Square / Triangle |
| Q / W | L1 / R1 |
| 1 / 2 | L2 / R2 |
| Tab | Select |

With `-SkipMovies` (or `-SkipIntro`), the launcher presses Start during full-screen movies.

## Project layout

| Directory | Purpose |
| --- | --- |
| `port/` | Windows runtime and Direct3D 12 renderer. See the [architecture notes](port/ARCHITECTURE.md). |
| `scripts/` | Tools for preparing the game files, building the port and running the game |
| `tests/` | Python tests and native test fixtures |
| `assets/screenshots/` | The screenshots shown above |
| `third_party/` | External code and its licenses |

## Contributing

If you hit a bug, tell us which commit and game version you're using, where it
happened and how to reproduce it. For slowdowns, include the scene, resolution
and frame rate.

<a name="source-only-distribution"></a>

## Game files and licenses

This repository contains the source code and tools for the port. Keep game files,
firmware, keys, saves, generated game code and raw captures in your local checkout.

Third-party code keeps its original licenses. [ps3recomp runtime notice](port/LICENSE.ps3recomp.txt) · [SDL2 license](port/LICENSE.SDL2.txt)

[GitHub repository](https://github.com/k1gs/Drakengard3Recompile) &middot; [Original GitLab repository](https://gitlab.thebakerc.at/k1gs/drakengard-recompile)

*An independent, unofficial fan project.*
