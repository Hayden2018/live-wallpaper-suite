# Live Wallpaper Suite

A standalone **Windows 10/11 C++20 / Win32 / Direct3D 11** 8-in-1 dynamic desktop wallpaper suite compiled into a single zero-dependency executable (`LiveWallpaperSuite.exe`, static `-MT` CRT, all 86 HLSL shaders precompiled to `/O3` DXBC `.cso` at build time and embedded as `RCDATA`).

## Included Wallpapers (8)

| ID | Name | Highlights & Interactions |
|---|---|---|
| `moonlit_sea` | **Moonlit Sea** | NASA LRO 2K Full Moon, cached night sky, drifting silver-lined clouds, 22-octave raymarched ocean with GGX moonglade, draggable Moon, procedural stereo ocean waves audio |
| `koi_pond` | **Koi Pond** | Top-down 3D Nishikigoi koi, cached DoF-blurred riverbed & 220 boulders, 2D wave-equation water, sculpted lily pads + lotus blossoms, River Sand / Dark Pebbles floors, Sunlit / Golden / Moonlit moods, draggable lily pads, hover ripples, double-click feed koi, stone splash audio |
| `solar_system` | **Solar System** | Boiling HDR Sun + corona bloom, cached 3D Milky Way sky, 8 planets + Earth's Moon, Saturn & Uranus rings with shadows, 2,200 faceted GPU-instanced asteroids, Sun-drag perspective orbiting + scroll zoom |
| `black_hole` | **Black Hole** | 5-MRT static Schwarzschild geodesic crossing cache + live rotating relativistic accretion disk, billowing 3D dark dust torus, razor-thin photon ring, Gargantua Gold / Blue Quasar / Crimson Void themes, drag-orbit + scroll zoom |
| `aurora_valley` | **Aurora Valley** | Cached 3-MRT 3D snow-mantled alpine massif, native-res cached starfield, half-res volumetric aurora with dilated ridge bleed, snow-dusted 3D spruce forest, meandering S-curve glacial river, 3 aurora palettes, single-click bare sky aurora excitation |
| `rainy_window` | **Rainy Window** | 5-pass HDR neon bokeh cityscape (adjustable Bokeh Size), 16-strip GPU-binned refracting plano-convex raindrops, glass mist, Tokyo Neon / Warm Amber / Midnight Blue moods, click-to-add-raindrops, stereo rain-on-glass audio |
| `lakeside_campfire` | **Campfire** | 3-MRT cached starry sky & 1024×1024 wet/dry PBR river shingle + panoramic reflection LUT, half-res 3D curl-volume flames, alligator-charred logs, Milky Way / Moonlit (horizontal-draggable NASA Moon + slender lake reflection) / Faint Aurora moods, lake click ripple, single-click sky meteor, crackling fire + lake audio |
| `fireworks` | **Fireworks** | 3 iconic taskbar-seated skylines — **Sydney** (Harbour Bridge + Opera House), **Hong Kong** (Bank of China Tower + Two IFC + HKCEC + Victoria Peak), and **Paris** (golden Eiffel Tower + Arc de Triomphe + Haussmann blocks) — with GPU-instanced 3D ballistic HDR shells (Chrysanthemum, Golden Willow, Dual-Core Peony, Palm Strobe, Crackling Crossette), firelit smoke, dynamic flash rim-lighting, instant bare-sky click bursts, stereo burst & crackle audio |

## 1080p GPU Performance (`--bench-all-gpu`)

Every scene is engineered to stay **well under `0.60 ms` @ `1920×1080`** on desktop GPUs (and run smoothly even on integrated graphics) via static sky/terrain/geodesic caching, prebaked 3D curl volumes, and half-resolution volumetric passes with native-resolution depth occlusion.

Measured via `LiveWallpaperSuite.exe --bench-all-gpu --sound=off` (`D3D11_QUERY_TIMESTAMP`, 15 warmup frames + 60 steady-state frames @ 60 FPS on an **NVIDIA GeForce RTX 4090**):

| Scene | Min (ms) | Median (ms) | Avg (ms) | P95 (ms) | Key GPU Optimization |
|---|---:|---:|---:|---:|---|
| `solar_system` | `0.089` | **`0.092`** | `0.141` | `0.282` | Cached Milky Way sky (`CopyResource` idle blit) + 8-tri faceted asteroids |
| `fireworks` | `0.098` | **`0.106`** | `0.164` | `0.365` | GPU-instanced HDR streaks + analytic skylines + 2-scale bloom |
| `moonlit_sea` | `0.172` | **`0.174`** | `0.203` | `0.258` | Cached night sky + analytic GGX ocean raymarch |
| `rainy_window` | `0.184` | **`0.193`** | `0.254` | `0.439` | 16-strip GPU-binned raindrops + half-res HDR bokeh |
| `black_hole` | `0.227` | **`0.243`** | `0.302` | `0.498` | 5-MRT static 208-step Schwarzschild geodesic crossing cache (**27.4×** faster) |
| `aurora_valley` | `0.239` | **`0.263`** | `0.288` | `0.390` | 3-MRT valley cache + native-res star cache + half-res aurora (**5.7×** faster) |
| `koi_pond` | `0.306` | **`0.311`** | `0.451` | `0.756` | Cached DoF riverbed & 220 boulders + analytic capillary wavelets |
| `lakeside_campfire` | `0.342` | **`0.369`** | `0.427` | `0.616` | 3-MRT sky/PBR shingle cache + 64³ 3D curl volume + half-res flames (**11.2×** faster) |

## Features
- **Instant Scene Switching & Stop/Resume:** Windows 11 Acrylic + Direct2D Fluent tray flyout with a symmetrical **4×2 (8-pill) switcher grid**, dynamically generated per-scene controls, and a bottom **Stop / Resume Wallpaper** button that cleanly reveals your original static Windows wallpaper at 0% GPU/audio (clicking any wallpaper pill auto-resumes). Switching tears down outgoing scene GPU & audio resources cleanly inside one shared D3D11 device/swapchain.
- **Sub-300 ms Cold Startup:** All shaders are precompiled at build time with `fxc.exe /O3 /Ges /Qstrip_reflect /Qstrip_debug` into embedded `.cso` RCDATA (with live disk `Reload Shaders` fallback).
- **0% GPU/Audio When Idle:** Automatically pauses rendering and stops/resets WASAPI audio when the desktop is covered by a maximized window, locked, display-off, or muted, and auto-ducks when another app plays audio.
- **Native Desktop Priority:** `WH_MOUSE_LL` + Windows MSAA icon priority leaves desktop icons, Explorer's marquee selection box, and `Ctrl+Scroll` icon resizing 100% untouched.
- **Unified Persistence:** Saves `[General]` (`ActiveScene`, `FPS`) and `[Scene.<id>]` settings to `settings.ini` next to the executable.

## Building

Requires Visual Studio 2022+ C++ Build Tools (x64), CMake 3.20+, Ninja, and Windows 10/11 SDK (`fxc.exe`).

```bat
build.bat Release
```

Output: `build\LiveWallpaperSuite.exe` (100% standalone — runs anywhere without `shaders/` or `assets/`).

## CLI Flags

- `--scene=<id>` — launch or preview a specific scene (`moonlit_sea`, `koi_pond`, `solar_system`, `black_hole`, `aurora_valley`, `rainy_window`, `lakeside_campfire`, `fireworks`)
- `--windowed` — run in a normal resizable window instead of attaching to the desktop
- `--duration=<sec>` — exit cleanly after `<sec>` seconds (useful for smoke tests)
- `--sound=off` — force all scene audio off
- `--fps=<24|30|60>` / `--scale=<0.25..1.0>` — override frame rate or internal render scale
- `--render-preview=<WxH>,<timeSec>,<out.png>` — render a headless PNG preview for `--scene=<id>` (plus scene-specific preview flags such as `--city=`, `--mood=`, `--palette=`, `--theme=`, `--bokeh=`, `--pitch=`, `--moon-x=`, `--ripple`, `--meteor`)
- `--test-switch-all` — automated self-test switching through all compiled scenes twice inside a single shared D3D11 device
- `--bench-all-gpu` — hardware `D3D11_QUERY_TIMESTAMP` GPU frametime benchmark (`1920×1080`, 15 warmup + 60 measured frames) across all 8 scenes
- `--bench-scene=<id>` — hardware GPU frametime benchmark for a single scene (supports scene preview flags such as `--mood=` or `--city=`)
- `--log` — write startup, benchmark, & scene-switch timings to `live_wallpaper_suite.log`

## Adding a New Wallpaper (DRY Plugin Pattern)

`TrayFlyout`, `SettingsStore`, `DesktopInputHook`, `SuiteEngine`, and `main.cpp` are 100% data-driven. Adding a new scene takes 4 self-contained steps:

1. **Reserve IDs:** Add a `SceneId` entry in `src/core/wallpaper_scene.h` and a 100-ID block in `src/resource.h` + guarded `#include` in `src/app.rc` + factory declaration in `src/scenes/scene_registry.h/.cpp` + ID in `CMakeLists.txt`'s `SUITE_SCENE_IDS`.
2. **Place HLSL shaders** in `shaders/<id>/` (compilable with `fxc.exe /O3 /Ges`).
3. **Create plugin files** in `src/scenes/<id>/`:
   - `resources.h` & `resources.rc` (plain integer literal IDs in your reserved block)
   - `scene.cmake` (append sources to `SUITE_SCENE_SOURCES`, call `suite_add_cso(...)`, define `SUITE_HAS_<UPPER_ID>`, append `.hlsl`/`.rc` to `SUITE_RC_DEPENDS`)
   - `<name>_scene.cpp` implementing `suite::IWallpaperScene` (`Descriptor()` declares sliders/pills/toggles/hidden keys; `Init`/`Resize`/`UpdateAndRender`/`Shutdown`; optional `StepSimulation`, `HitTestSwallowDrag`, `OnDesktopInput`, and `suite::WasapiAudioEngine`).
4. **Build:** Run `build.bat Release` — CMake automatically precompiles all `.cso` shaders, embeds RCDATA, wires the scene into the 2-row tray switcher, and persists its controls to `settings.ini`.

## License

MIT License — see [LICENSE](LICENSE).
