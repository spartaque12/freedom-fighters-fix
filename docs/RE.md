# Freedom Fighters (PC, 2003) — reverse-engineering map

Reference for modding `Freedom.Exe` (3,706,880 bytes, Sep 2003). Static analysis with pefile + capstone; nothing here comes from source.
Addresses are absolute VAs. RVA = VA − 0x400000.

Confidence: **C** = confirmed (read in disassembly), **L** = likely (strong inference), **G** = guess.
Items marked ✔ were re-checked in disassembly when building the high-fps fix.

Disassemble any address with:

```
python -I tools\disasm.py "<game folder>\Freedom.Exe" 5D44C0 30
```

## 1. Binary layout

| Module | Base | Reloc | Notes |
|---|---|---|---|
| Freedom.Exe | 0x400000 | **No `.reloc`** | Not packed. ✔ `.text` 0x401000, `.rdata` 0x6FF000, `.data` 0x74B000 (vsize 0x15A000), `.rsrc` 0x8A5000. Entry 0x64D996. Internal name `FreedomFighter.Exe`, 391 exports. PE timestamp is bogus (1987), so treat as a possibly modified build and byte-guard every patch. |
| RenderD3D, SDL_Engine, ScriptInterfaces, SoundEngine | inside the exe | — | The "DLL" names in Freedom.ini resolve to statically linked code. Identified by source paths (`renderd3d\renderwinteld3ddraw.cpp`, `SDL_Engine\scriptvm.cpp`, `ScriptInterfaces\*_if.cpp`, `soundengine\sound.cpp`). |
| DieselPowerImplementation.dll | 0x10000000 | yes | Sound synth, loaded by name (string 0x783E1A). |
| OpenAL32 / eax / a3d | — | — | Audio backends; eax imported by ordinal 6. |
| d3d8.dll (3 KB) | 0x10000000 | yes | "Tiny DLL Proxy": forwards to system d3d8, loads `ffw.dll`. |
| ffw.dll | 0x10000000 | yes | nemesis2000 widescreen fix; reads `ff.ini`, patches the exe with VirtualProtect (FOV/aspect around 0x517193–0x517FC0, not fully mapped). |
| dinput8.dll (ours) | — | — | The high-fps fix (`src/ffhfr.c`). Exe imports only `DirectInput8Create` from dinput8. |
| python20.dll | — | — | No reference in the exe; likely unused. Scripting is the SDL_Engine VM. |

Exe imports from DX/audio: `Direct3DCreate8`, `DirectInput8Create`, `DirectDrawCreate`, dsound ord 2, eax ord 6.
Timing imports: `QueryPerformanceCounter` (IAT 0x6FF110), `Sleep` (0x6FF10C), msvcrt `clock` (0x6FF1D4). No timeGetTime/GetTickCount/QueryPerformanceFrequency.

### Exported factories

| Export | VA |
|---|---|
| Create | 0x6AD290 |
| CreateD3DDll | 0x680FF0 |
| CreateProjectIf | 0x4F6060 |
| CreateScriptEngine | 0x5B0520 |
| CreateScriptInterfaces | 0x5951A0 |
| RunEngine | 0x5D19C0 |
| NotifyDestroy | 0x5B0540 |
| EditPrint | 0x5D19A0 |

### Class info

MSVC RTTI is sparse (38 `.?AV` names: script VM, sound, ZDllBase, ZException*, CConsoleCommand). Game classes use Glacier class-info objects, exported as `?<Class>_ClassInfo@@3VZGEOMCLASSINFO@@A` (geoms) and `...ZROUTCLASSINFO...` (routines = behaviours attached to a geom).

| Class | VA | Kind |
|---|---|---|
| ZCAMERA | 0x78C060 | geom |
| ZCAMERA_BaseCamera | 0x7A2458 | routine |
| ZCAMERA_MainCameraControl | 0x788500 | routine |
| ZCAMERA_FFCamera1 | 0x78A720 | routine |
| ZCAMERA_FFCam | 0x78A75C | routine |
| ZGEOM_ZCamHelper | 0x78A798 | routine |
| ZGEOM_CCameraBox | 0x78A7D4 | routine |
| ZGEOM_ShakeCamera | 0x78A6E4 | routine |
| ZFFCameraClass | 0x78B1D4 | geom |
| ZFFHERO | 0x78B0B0 | geom |
| ZPlayer | 0x78CAD4 | geom |
| ZItemWeapon | 0x78CDFC | geom |
| ZFFActor, ZActor, ZLNKOBJ, ZIKLNKOBJ, ZLNKWHANDS, ZGEOM_ZActionControlMap | exported | — |

## 2. Time and the frame loop

`g_pSys` at **0x78D0AC** ✔ points to the `ZSysInterfaceWintel` singleton (vtable 0x71A100).

1. **`ZSys::Frame` 0x5D42E0** (C): pump messages, `this->vt[0x15C]()` (UpdateTime), then `[sys+0xA0]->vt[0x9C](arg)` which runs **update and render together**, then `this->vt[0xD0]()`. No limiter.
2. **`ZSys::UpdateTime` 0x5D44C0**, vtable slot **0x71A25C** ✔: gets absolute ticks via `vt[0x160]`, `prev=[+0x44]`, `[+0x44] = [+0x50] + ticks` unless paused (`[sys+0xA0]->vt[0xB8]`), `[+0x4C] = (cur−prev)/1024`.
3. **`ZSys::GetTime` 0x5D57E0**, slot 0x71A260 ✔: wall time from `clock()*0.001` → `[+0x10]`. Raw dt = (counter − `[+0x2CE0]`) / float `[+0x5C]`; counter is QPC if byte `[+0x27A5]` else rdtsc via `vt[0x1C4]`. Clamp ≤ 1.0 (0x6FF898), smooth `s = 0.7s + 0.3dt` in double `[+0x2CE8]`, clamp ≤ 0.1 (double 0x71A308), × time multiplier `[+0x2448]`, add to double game time `[+0x18]`, return `ftol(t*1024)` → `[+0x34]`. Byte `[+0x2467]` selects a wall-clock dt path; byte `[+0x2F08]` skips the update.
4. **`ZSys::CalibrateTimer` 0x5D5BC0**, slot 0x71A270 (C): forces rdtsc, `Sleep(500)`, freq = Δtsc/0.5. Oversleep makes the game run up to ~3 % slow.

Consequences:

- Time is **integer ticks of 1/1024 s**. dt per frame: 60 fps → 17/18 ticks, 240 → 4,4,4,5, 256 → 4, 204.8 → 5. Above 1024 fps dt can be 0.
- ~690 sites read `[sys+0x44]`, ~160 read `[sys+0x4C]`. 1/1024 (0x6FF918) has 346 refs, 1024.0 (0x6FF71C) 316.
- 60.0f at **0x701100** ✔ (31 refs) is used in `dt*60` normalisations, e.g. 0x556392, 0x477DE9. 0x477DDD substitutes 0.001 when Δticks = 0.

## 3. Known frame-rate bugs

| System | Site | Status |
|---|---|---|
| Hero walk/run state | `ZFFHeroMovement::Step` 0x4C5760. 0x4C57A4–0x4C57D7 ✔: `v = (v + displacement) * 0.125` on vec3 `[this+0x544]` (`push 0x3E000000` at **0x4C57D0**, call vec3-scale 0x5F83B0). 0x4C5808 ✔: `speed = |v| * [0x7083C0]` (480.0f, only reader). Compared to 10 (0x6FF8F8), 200, 400 to clear/demote walk/run bits 0–1 of `[hero+0x450]`. Per-frame displacement ⇒ speed ∝ 60/fps. | **Fixed** by `ffhfr`: per frame writes k = 0.125^(dt·60) into the push immediate and K = (480/7)(1−k)/(k·dt·60) into 0x7083C0. At 60 fps that is exactly 0.125 / 480. |
| Jump (running leap vs standing) | `ZFFHeroMovementJump::Start` 0x4C5DC0 picks Leap_Forward `[this+0x570]` only if `[hero+0x450] & 3`, else standing `[this+0x588]`. Takeoff 0x4C6097–0x4C6105 at start + 2×0.04 s, one-frame lift `15 − y`, sets 0x20000000. | Likely fixed as a downstream of the walk/run fix (L). |
| Stairs | "Run*Stair*", "Walk_Stair*Down" anim slots registered in zmovement.cpp 0x557880–0x557933; no other users found. | **Unknown** |
| Camera | CamHelper 0x476000–0x47E200 mostly normalises by `dt*60`. Candidates: tick jitter at non-power-of-two rates, or a per-frame smoothing without dt. | **Unknown** (G) |

Where to hunt next: callers of vec3-scale 0x5F83B0 and the scalar smoothing helpers in 0x476000–0x47E200 (camera) and 0x4C4E00–0x4CC400 (hero movement) that apply a constant factor once per frame without `[sys+0x4C]`. Fix each the same way as the speed estimator.

## 4. Functions

### Globals

| VA | Name | Conf | Evidence |
|---|---|---|---|
| 0x78D0AC | g_pSys | C ✔ | 10,619 refs; vtable 0x71A100 |
| 0x78D0A0 | g_pMemMgr (vt+8 alloc, vt+0x10 free) | L | fallbacks 0x4C686A/0x4C68B0 |
| 0x78D0A4 | g_pLog (vt+0x20 → stream, stream vt+0x2C printf) | L | 0x5D5C63 |
| 0x78D0C8 | actor manager (count +4, ZActor*[] +8, flag +0xAB8) | L | loop 0x42E2E3 |
| 0x78D0C0 | debug-break callback | L | 0x4C561C |
| 0x7A2DB0 | identity D3DMATRIX | C | default arg in 0x684A60 |
| 0x6FF918 / 0x6FF71C | 1/1024, 1024.0 | C | |
| 0x701100 | 60.0f | C ✔ | |
| 0x7083C0 | 480.0f hero speed scale | C ✔ | |
| 0x71A308 | 0.1 (double) max dt | C ✔ | |

### System

| VA | Name | Conf |
|---|---|---|
| 0x71A100 | ZSysInterfaceWintel vtable (~0x1FC bytes) | C |
| 0x5D42E0 | ZSys::Frame(arg) | C |
| 0x5D44C0 | ZSys::UpdateTime() — vt+0x15C | C ✔ |
| 0x5D57E0 | ZSys::GetTime(int* outTicks) — vt+0x160 | C ✔ |
| 0x5D5A90 | ZSys::ResetTime() — vt+0x168 | L |
| 0x5D5B10 | ZSys::ResyncTimer() — vt+0x16C | L |
| 0x5D5BC0 | ZSys::CalibrateTimer() — vt+0x170 | C |
| 0x5D5CC0 | ZSys::Sleep(float ms) — vt+0x174 | C |
| 0x5D5D30 | ZSys::GetCycles(file,line) — vt+0x1C4, rdtsc | C |
| vt+0x5C | ZSys::GetIniValue(const char*, char**) → bool | C |
| vt+0x1A0 | ZSys::RegisterConsoleVar(CConsoleCommand*) | L |
| 0x5E2E80 (vt+0x1C8) | sets fixed-dt flag `[sys+0x2467]` | L |
| 0x5D4530 | Freedom.ini parsing | C |
| 0x5D3A70 | render DLL select ("RenderD3D.DLL") | C |
| 0x60A7A0 | CConsoleCommand::ctor(name, desc, default) | L |
| 0x5901B0 | renderbase console vars (ip_*, r_*) | C |
| 0x673E60 | engine frame tail, sound update | L |
| 0x64DAF4 | _ftol | C |

### Renderer (ZRenderD3D)

| VA | Name | Conf |
|---|---|---|
| 0x684A60 | SetProjection(const D3DMATRIX*): cache +0x1448, SetTransform(3) | C |
| 0x684AB0 | SetView(const D3DMATRIX*): cache +0x1488, SetTransform(2). Callers 0x684C69, 0x693141, 0x694D5B | C |
| 0x684B00 | SetWorld(const D3DMATRIX*): cache +0x14C8, SetTransform(256) | C |
| ~0x69307B | draw-batch setup: world `[item+0x20]`, view `[item+0x24]`, proj `[item+0x28]` | C |
| 0x682A8C, 0x685129, 0x68D238 | Present call sites (device vt+0x3C) | L |

### Camera

| VA | Name | Conf |
|---|---|---|
| 0x669290 | ZCAMERA_BaseCamera::Init — CameraNear/Far/TargetLen/BackColor/FOV | C |
| 0x404950 region | MainCameraControl frame update; 0x404B70 polls "ToggleFreeCam", flips byte `[this+0x6A]` | C (toggle) |
| 0x403F9A, 0x4042A5, 0x404326 | MainCameraControl messages: GetFollowGeom, CamFollowGeom, Activate/DeactivateCamera, Add/RemoveForceCamera | C |
| 0x471FBA–0x4738E1 | ZCAMERA_FFCamera1 (FFCamera1.cpp); ctor registers "TestCam" at 0x47204D → this+0x60C | C |
| 0x476560–0x4765C6 | ZCamHelper ctor: control mode `[+0xE5C]=1`, 0 if ini FFControlMode = "A" | C |
| 0x476A90–0x476BF0 | ZCamHelper::Init: camera ref, CrossHair/CrossHair2..4 by player index | C |
| 0x477030 | CamHelper vt+0x84: input dead-zone reset (**not** the frame update; see §9) | C |
| 0x478A30 | zoom/aim spring timers only | C |
| 0x478790 / 0x479DE0 | update view pivot `ch+0xCA0` and view matrix `ch+0xCB8` (modes 0–2 / mode 3) | C |
| 0x47B110 | **ZCamHelper::WorldToScreen(vec2* out, vec3* world)**, `ret 8`, used for the crosshair; clamps x ±0.44, y ±0.46. (Earlier map called it SetCameraPos: wrong.) | C |
| 0x47B3F0 | raycast helper (out, from, dir, 0x10, 1, 0), used for the aim point | C |
| 0x4768D3 | "AutoAimAngle" console var | C |
| 0x517880 | engine camera helper (projection/angles) | G |

### Hero and movement

| VA | Name | Conf |
|---|---|---|
| 0x4A5280 | ZFFHERO::ctor, vtable 0x706EC8 | C |
| 0x4A5343, 0x4A536F | hero handles EnableCamera / DisableCamera messages | C |
| 0x4A5E30 | hero model select ("*Hero", "*HeroSoviet"); player index `[+0x6E0]` | C |
| 0x4AB440–0x4AB490 | anim IDs incl. UB_Aim_Pistol_FirstPerson (+0x7AC), UB_Aim_Rifle_FirstPerson (+0x7B0), UB_Aim_Rpg_FirstPerson | C |
| 0x4B0B80 | ZFFHERO::GetFFCamera1(), cached +0x8C0 | C |
| 0x4AB760 | get current weapon item | G |
| 0x45F010 | ZActionControlMap default bindings | C |
| 0x4C5640 | ZFFHeroMovement::GetDesiredMove | L |
| 0x4C5580 | ZFFHeroMovement::SelectAnimSet(flags) | L |
| 0x4C5760 | ZFFHeroMovement::Step (speed estimator) | C ✔ |
| 0x4C59E0 | movement anim phase advance (dt at 0x4C5A1D) | L |
| 0x4C5DC0 / 0x4C5F00 / 0x4C5FB0 | ZFFHeroMovementJump::Start / GetAnimFrame / Step | C |
| 0x4C67D0 | jump anim registration | C |
| 0x4C772B | fall / Land_Soft registration | C |
| 0x556350 | ZMovement::GetDt(): `[this+0x18]` override else `[sys+0x4C]` | C |
| 0x557880 | ZMovement anim registration | C |
| 0x42E2A0 | actor collision push (ZLIST_ActorCollision) | L |

### Math

| VA | Name |
|---|---|
| 0x5F8390 | vec3 out(ecx) = scalar * vec3(edx) |
| 0x5F83B0 | vec3(ecx) *= scalar (stack) ✔ |
| 0x5F83D0 | vec3 negate |
| 0x5F8430 | vec3 set length |

## 5. Structs

### ZSysInterfaceWintel (`*0x78D0AC`)

| Off | Type | Meaning | Conf |
|---|---|---|---|
| +0x08 | double | accumulated wall dt | L |
| +0x10 | double | wall time s | C ✔ |
| +0x18 | double | game time s | C ✔ |
| +0x20/+0x28 | int | wall ticks cur/prev | C |
| +0x24 | float | wall dt | C ✔ |
| +0x34 | int | absolute game ticks | C ✔ |
| +0x38 | float | unquantised game dt | C ✔ |
| +0x44/+0x48 | int | game ticks this/prev frame | C ✔ |
| +0x4C | float | frame dt s | C ✔ |
| +0x50 | int | tick base offset | L ✔ |
| +0x5C | float | counter frequency | C ✔ |
| +0x70/+0x71 | byte | mode flags | G |
| +0xA0 | ptr | engine DB: vt+0x58 ref→obj, vt+0x9C update+render, vt+0xB8 IsPaused, vt+0x138 scene params | C/L |
| +0x220C | ptr | input/action manager; vt+0x38 IsAction(name,0) | C |
| +0x2214 | ptr | render window (HWND +0x144) | L |
| +0x23A4 | ptr | sound engine | L |
| +0x23A8 | ptr | render DLL object | L |
| +0x2448 | float | time multiplier (ip_timemultiplier) | C ✔ |
| +0x2467 | byte | wall-clock dt mode | L ✔ |
| +0x27A5 | byte | use QPC | C ✔ |
| +0x2CE0 | int64 | last counter | C ✔ |
| +0x2CE8 | double | smoothed dt | C ✔ |
| +0x2F08 | byte | skip time update | L ✔ |

### ZRenderD3D

+0x1394 `IDirect3DDevice8*`, +0x1448 proj cache, +0x1488 view cache, +0x14C8 world cache (all C).

### Routine base

+0x44 owner geom (C).

### ZGEOM vtable

Geom virtuals forward to the scene node at `[geom+8]` (C). All thiscall, callee cleans.

| Slot | Node fn | Meaning |
|---|---|---|
| +0x74 | 0x605D30 | SetLocalMatPos(mat3*, vec3*) |
| +0x78 | 0x606140 | SetWorldPos(vec3*) |
| +0x7C | 0x606270 | SetWorldMatPos(mat3*, vec3*) |
| +0x80 | 0x6069E0 | GetWorldMatPos(mat3*, vec3*) |
| +0x84 | 0x607120 | local-to-world point, in place |
| +0x88 | 0x6071C0 | local-to-world direction |
| +0x8C | 0x606ED0 | world-to-local point (**not** SetPos) |
| +0x90 | 0x606F80 | world-to-local direction |
| +0xBC | 0x6057B0 | Hide(bool) — hero slot 0x51D900 is the forwarder |
| +0xC4 | 0x605720 | HideRecursive(bool) — hero slot 0x51D910 |

Node: local mat +0x00, local pos +0x24, flags +0x3C, parent +0x50; flag setter 0x605540(set, clear) `ret 8`.
mat3 is 9 floats, rows forward (+0x00), up (+0x0C), right (+0x18). **Y is up, units are cm.**

### ZCAMERA vtable

+0x214 SetNear, +0x218 SetFar, +0x21C SetBackColor, +0x220 SetTargetLen (C); +0x224 SetFOV (L).

### ZFFHERO (vtable 0x706EC8)

| Off | Meaning | Conf |
|---|---|---|
| +0x450 | state flags | C |
| +0x6CC | main camera ref | C |
| +0x6E0 | player index 1–4 | C |
| +0x7AC/+0x7B0 | first-person aim anim IDs (pistol/rifle) | C |
| +0x86C | turn rate | L |
| +0x8B0 | routine container | L |
| +0x8C0 | cached FFCamera1* | C |

Flags at +0x450: bits 0–1 walk/run (C), 2–4 direction variants (L), 0x20/0x40 turning L/R (L), 0x400 sneak/crouch (L), 0x0C000000 blocks jump (C), 0x08000000 alt idle (L), 0x10000000 anim set +0x528 (L), 0x20000000 airborne (C).

### ZCamHelper

| Off | Meaning | Conf |
|---|---|---|
| +0x44 | hero | C |
| +0xAEC | crosshair ref | C |
| +0xAF8 | zoom/distance factor (×15/20/25) | G |
| +0xB20 | float 500.0 | G |
| +0xB64 | FFCamera1* | C |
| +0xC9C | main camera ref | C |
| +0xCDC | camera position vec3 | C |
| +0xCE8 | camera rotation mat3 | C |
| +0xE10 | camera disabled byte | L |
| +0xE5C | control mode | C |

### ZFFHeroMovement

+0x04 / +0x370 hero (C), +0x0C anim phase (L), +0x18 dt override (C), +0x24 current anim set (L), +0x540 stuck accumulator (L), +0x544 smoothed displacement vec3 (C ✔).

### ZFFHeroMovementJump

+0x55C start time (C), +0x560 start height (L), +0x564 takeoff pending (C), +0x56C landing (L), +0x570/+0x588 leap/standing anim (C), +0x5A0 chosen anim (C), +0x5A4 takeoff frame 2.0, +0x5A8/+0x5AC air frame 27.0, +0x5B0 end frame 30.0 (C).

### Animation header

+0x60/+0x64 first/last frame, +0x6C int fps (25) (L).

## 6. Console vars, ini keys, actions

- **Console vars** (CConsoleCommand): ip_timemultiplier, ip_debug, ip_timers, ip_displaymemory, r_show_frame_rate, r_show_cursor, r_font_size, r_fog*, r_gamma, r_show_draw_modes, d_boneson, cam_coli_enable, cam_coli_len, cam_coli_check_static, cam_coli_check_dynamic, TestCam, AutoAimAngle, GtaAutoStrafeOnFire, Show_Follow, ShowWayPoints. How to open the console in retail is unknown.
- **Freedom.ini keys**: ShowFrameRate (string 0x765028, read 0x591F47; syntax unverified), EnableTripleBuffering, DisableVSync, Window, FFControlMode, UseTryCatchMainLoop, EnableTimers, ScriptDebug, StartUpperPos, Antialias, Anisotropy.
- **Actions** (bindable in keyboard.cfg `<Mapping Action="...">`): ToggleFreeCam, ToggleTestCam, HoldPrecisionAim, FlyMoOn/Off, GodOn/Off, SlowMoOn/Off, FastMoOn/Off. Whether debug actions work in retail is unverified.

## 8. How to hook

- Inject through the `dinput8.dll` proxy (`src/ffhfr.c`). It coexists with the d3d8.dll → ffw.dll chain. The exe has a fixed base, so patch absolute addresses from `DllMain`, but byte-guard every site first (see `is_known_exe`).
- Per-frame tick: vtable slot 0x71A25C (`ZSys::UpdateTime`). `ffhfr` already owns it; add new per-frame work in `hook_update_time` rather than hooking it twice.
- For code detours, the exe is plain MSVC 6-era x86 with no CFG, so a 5-byte `jmp` with a trampoline works. Check the first instructions are relocatable before overwriting. `weapon.c` (hit counter on 0x420B20) is a working example.
- Rendering on top: `ui.cpp` redirects the exe's `Direct3DCreate8` import, then vtable-hooks IDirect3D8::CreateDevice (slot 15) and the device's Reset (14) / Present (15). Input: the proxy hooks IDirectInput8::CreateDevice (3) and the devices' GetDeviceState (9) / GetDeviceData (10).

## 10. Weapons and bullets

Implemented in `src/weapon.c`. ✔ = re-checked.

**Warning**: the 60.0f at 0x701100 is also the `60/ShotsPerMinute` constant in the weapon template loader (0x55E287). Never rewrite it.

**Shot flow (C)**

- Refire: `ZItemWeapon::FrameUpdate` (~0x561520) fires when `ftol((interval + last)*1024) <= [sys+0x44]`, then `last = now` (0x56160E–0x56161C, no carry), so the interval rounds up to whole frames. Interval getter: template vt+0x338 = **0x715D60 → 0x55E8B0** (`fld [ecx+0xC0]; ret`) ✔, read at 0x5604F2, 0x560729, 0x5615AE.
- Fire: `ZItemWeapon::Fire` 0x5608C0 (vt+0x390) sends "Activate" to a pooled bullet {owner, weapon, velocity, far range, isGrenade, isMolotov, aim point, precision·[weapon+0xD4]}. `[weapon+0xD4]` is always 1.0 (no bloom).
- Bullet: `ZGEOM_Projectile` (vtable 0x7002F0, ctor 0x420310, size 0xA4). Step 0x4220B0 (vt+0x3C) moves `(now−last)·velocity` and raycasts it with **0x4213A0**; a hit goes to **0x420B20** ✔ (thiscall(proj, ray*), `ret 4`, first 7 bytes `6A FF 68 9B EE 6E 00`), which sends "ProjectileHit" with distance `[proj+0x58]`.
- Penetration (0x4221C1–0x422227 ✔): if the hit node has bit 4 in `[node+0x3C]` and bullet flag 1 is set, the bullet passes through and stores the object in `[proj+0x68]` (ignore-once); otherwise flag 8 (dead).
- **Re-hit bug**: 0x4213A0 ignores `[proj+0x68]` for one raycast and then clears it at **0x421558** (`C7 46 68 00 00 00 00`) ✔. A step that ends inside a body lets the next frame's ray hit it again; shorter steps at high fps make that likelier. Fix: NOP those 7 bytes (flags unaffected; the `je` at 0x421560 tests bl from 0x421556).
- Damage: actor handler 0x4A2680, hero handler 0x4AB7E0: `template->vt[0x35C](weapon, dist)` (0x55ED20, near/far lerp × DamageMul) × body-part multiplier 0x550890. No dt term.
- NPC shot throttle: 3 shots per frame globally, counter 0x78CF38 / 0x78CF3C (0x56156A).

**ZItemTemplateWeapon** (vtable 0x715A28, ctor 0x55DDB0, factory 0x564580, size 0x12C): +0xA8 muzzle velocity cm/s, +0xAC precision, +0xB0/+0xB4 near/far range cm, +0xB8 DamageMul, +0xBC Impact, +0xC0 shot interval s. Slots +0x338 interval, +0x344 velocity, +0x34C far range, +0x350 precision, +0x35C GetDamage 0x55ED20, +0x360 impact falloff 0x55EE10.

**ZItemWeapon** (vtable 0x715DA8, ctor 0x55EE90): +0xAC..B4 aim target, +0xBC ammo in magazine, +0xC1 trigger held, +0xC8 burst left, +0xD4 spread mul, +0xD8 last shot time s, +0xDC fire mode, +0x110..118 one-shot muzzle override. Slots +0x350 GetTemplate, +0x368 CanFire 0x5604B0, +0x37C 0x560700, +0x388 PullTrigger 0x5607C0, +0x38C Release 0x5608A0, +0x390 Fire 0x5608C0. BlockFire byte 0x78CF37.

**ZGEOM_Projectile fields**: +0x48 fuse, +0x54 velocity·0.01, +0x58 distance travelled, +0x5C max range, +0x60 owner ref, +0x64 weapon ref, +0x68 ignore-once ref, +0x6C last step time, +0x84 activation time, +0x8C flags (1 canPenetrate, 2 resting, 8 dead, 0x10 grenade, 0x20 molotov, 0x40 warned), +0x90 ray struct (+0x34 fraction, +0x48 hit ref). Grenade step 0x4216B0 (gravity −982), explode 0x421590, aim-at-point 0x422670, OnMessage 0x422320 (vt+0x44).

**Damage receivers**: ZFFActor (vtable 0x706760) ProjectileHit vt+0x6CC = 0x4A2680, ApplyDamage(DamageInfo*) vt+0x6C8 = 0x4A2110 (`[info+0x28]` damage, `[info+8]` type). ZFFHERO ProjectileHit vt+0x670 = 0x4AB7E0 (armor `+0x854`), DamageInfo vt+0x66C = 0x4ABC10, health apply 0x4AB4A0.

**Not traced yet**: hero auto-aim convergence (AutoAimAngle, AutoAimTargetRef 0x4A54F5, weapon aim setter vt+0x32C), AI reaction/aim timers, and the fire/molotov/explosion damage boxes (DamageBox.cpp, FireDamageBox, Explode.cpp around 0x45D000 and 0x48D000–0x492000). Those are the likeliest place for a per-frame damage tick if bullets turn out not to be the whole story.

## 11. GOG re-release build

`Freedom.Exe` 3,353,080 bytes, PE TimeDateStamp 0x6012DF0F, SizeOfImage 0x44D000, SHA-256 EAEAB2ED…506F.
A full rebuild with a modern MSVC: **ASLR on** (has `.reloc`), SSE floating point, and byte-packed
structs, so most field offsets moved by small, non-constant amounts. All values below are **RVAs**
(module base + rva). Everything here was read in disassembly and confirmed at runtime by the fix.
None of the frame-rate bugs were fixed in the re-release.

| Item | Retail VA | GOG RVA |
|---|---|---|
| ZSysInterfaceWintel vtable (RTTI `.?AVZSysInterfaceWintel@@`) | 0x71A100 | 0x277834 |
| UpdateTime vtable slot (+0x15C) / function | 0x71A25C / 0x5D44C0 | 0x277990 / 0x20F70 |
| GetTime slot (+0x160) / function (`ret 4`) | 0x71A260 / 0x5D57E0 | 0x277994 / 0x21250 |
| CalibrateTimer (only runs when freq == 0) | 0x5D5BC0 | 0x20060 |
| GetCycles slot | vt+0x1C4 | vt+0x1C8 |
| g_pSys | 0x78D0AC | 0x30039C |
| ZSys::Frame | 0x5D42E0 | 0x21D30 |
| 62.5 fps cap: spin until 16 ms (`ja` after `comisd`, double 0.016 at 0x2785E0) | — | 0x21E9E (`77 C0`) |
| Hero estimator: 0.125f immediate | 0x4C57D1 (`push imm`) | 0x1E5766 (`mov [esp], imm`) |
| Hero estimator: speed scale | `fmul [480.0f]` 0x7083C0 | `mulss [60.0f]` then `mulss [8.0f]`; disp32 of the 8.0f operand at 0x1E57CA → 0x280A5C (both constants shared) |
| ZFFHeroMovement::Step | 0x4C5760 | 0x1E56F0 |
| Bullet re-hit clear `mov [esi+X],0` | 0x421558 (X=0x68) | 0xB8F7C (X=0x65) |
| ZItemTemplateWeapon vtable / interval slot (+0x338) / getter | 0x715A28 / 0x715D60 / 0x55E8B0 | 0x286F1C / 0x287254 / 0x6EC60 |
| Projectile hit processing | 0x420B20 | 0xBA2C0 (head `55 8B EC 6A FF` is position-independent) |

ZSysInterfaceWintel fields (retail → GOG): ticks this/prev frame +0x44/+0x48 → +0x40/+0x44; frame dt
float +0x4C → +0x48; tick base +0x50 → +0x4C; counter frequency +0x5C → +0x58; engine DB +0xA0 → +0x9B;
time multiplier +0x2448 → +0x1B40; wall-dt mode +0x2467 → +0x1B5C; use-QPC +0x27A5 → +0x1E90;
last counter +0x2CE0 → +0x23C6; smoothed dt +0x2CE8 → +0x23CE; skip-update +0x2F08 → +0x25E8.

Other GOG fields: ZFFHeroMovement smoothed vec3 +0x53F (retail +0x544), hero ptr +0x36D (+0x370);
hero flags +0x417 (+0x450); projectile ignore-once +0x65 (+0x68), activation time +0x81 (+0x84,
inferred); ray hit ref +0x44 (+0x48).

The re-release still defaults to the Sleep-calibrated rdtsc clock. `DisableVSync`,
`EnableTripleBuffering` and `ShowFrameRate` are still read; the ini lives under the user's profile
(`SHGetKnownFolderPath` + `\IO Interactive\Freedom Fighters\`). Launcher.exe does not load dinput8.

**The widescreen fix (ffw.dll) must not load into the GOG exe**: it patches fixed retail addresses
and crashes the re-release at startup. The fix loads ffw.dll itself only for the retail build.
