# Freedom Fighters high frame rate fix

A drop-in fix that lets **Freedom Fighters (2003, IO Interactive)** run above 60 fps without
breaking gameplay, with an in-game settings window.

Above 60 fps the stock game misbehaves: the hero can't hold a run, running jumps turn into
standing jumps, and bullets become deadlier. This fix corrects those at any frame rate and adds a
precise frame limiter.

## Supported version

- Tested with the **2003 retail `Freedom.Exe` (3,706,880 bytes)**, the same executable
  nemesis2000's widescreen fix supports. SHA-256:
  `37E0B44E1418A10AE75E2E774A5529CC65B172BC7464107DCFF0D43AD2CE08A9`.
- Other builds (Steam, GOG, other patches) are untested. The fix checks the exe's code bytes before
  patching anything; on an unknown build it leaves the game untouched and logs why
  (set `Log=1` in `ffhfr.ini`).
- Works alongside nemesis2000's widescreen fix (`d3d8.dll` + `ffw.dll`).

## Install

1. Download `FreedomFighters-HighFPS-Fix.zip` from the
   [latest release](../../releases/latest).
2. Copy `dinput8.dll` and `ffhfr.ini` into the game folder, next to `Freedom.Exe`.
3. Start the game. Press **Insert** in game for the settings window.

To uninstall, delete `dinput8.dll`, `ffhfr.ini` and `ffhfr_imgui.ini` from the game folder.

## What it fixes

| Problem above 60 fps | Fix |
|---|---|
| Hero speed estimator assumes 60 fps, so the hero can't hold a run and running jumps become standing jumps | Rescales the estimator by frame time every frame (identical to stock at 60 fps) |
| A bullet can register a second full hit on the same body across frames, so weapons get deadlier | Keeps the last penetrated body ignored for the rest of the bullet's life |
| Weapon refire time rounds up to whole frames, so some weapons fire faster at high fps | Returns an interval that matches the 60 fps timing at any frame rate |
| No frame cap; the game's clock is calibrated with a 500 ms Sleep and can run a few percent slow | Precise frame limiter; switches the game to its QueryPerformanceCounter clock |

The game counts time in 1/1024 s ticks, so **256 fps** and **204.8 fps** give perfectly even frame
times. Other rates alternate between two tick counts (240 fps: 4, 4, 4, 5 ticks).

## Settings (`ffhfr.ini`, or press Insert in game)

```ini
[ffhfr]
FpsLimit=240          ; 0 = uncapped (keep it at or below ~500)
FixHeroSpeed=1
FixBulletRehit=1
FixRefire=1
UseQPC=1              ; read at startup
Log=0                 ; 1 writes ffhfr.log next to the exe
```

### Settings window

Press **Insert** in game for a settings window (Dear ImGui) with the same options; **Save** writes them to `ffhfr.ini`. `[ui] MenuKey` changes the key, `[ui] Enable=0` turns the window off.

## Known limits

- Stairs and camera behaviour above 60 fps were not root-caused; report anything that still breaks.
- NPC movement, vehicles and physics were not audited.
- Above ~1000 fps a frame can last zero game ticks; keep `FpsLimit` at or below ~500.

## Building

Requires Visual Studio 2022 Build Tools with the x86 compiler. Run `build.cmd`; it produces
`src\dinput8.dll`. `install.cmd "<game folder>"` copies it into the game.

Reverse-engineering notes (addresses, structures, the frame loop, hero movement, bullets) are in
[docs/RE.md](docs/RE.md).

## AI usage

This fix was developed with an AI coding assistant (Anthropic's Claude, via Claude Code). The
assistant did the reverse engineering, wrote the code and wrote this documentation, under the
author's direction. The author tested the result in game.

## License

MIT for this project's code. Dear ImGui is MIT; the Direct3D 8 headers are LGPL 2.1 (from Wine);
see `LICENSE` and `third_party/`.
