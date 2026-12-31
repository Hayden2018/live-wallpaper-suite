# Live Wallpaper Suite

A standalone **Windows 10/11 C++20 / Win32 / Direct3D 11** 8-in-1 dynamic desktop wallpaper suite compiled into a single zero-dependency executable (`LiveWallpaperSuite.exe`, static `-MT` CRT, all 80 HLSL shaders precompiled to `/O3` DXBC `.cso` at build time and embedded as `RCDATA`).

## Included Wallpapers (8)

| ID | Name | Highlights & Interactions |
|---|---|---|
| `moonlit_sea` | **Moonlit Sea** | NASA LRO 2K Full Moon, cached night sky, drifting silver-lined clouds, 22-octave raymarched ocean with GGX moonglade, draggable Moon, procedural stereo ocean waves audio |
| `koi_pond` | **Koi Pond** | Top-down 3D Nishikigoi koi, 2D wave-equation water, sculpted lily pads + lotus blossoms, River Sand / Dark Pebbles floors, Sunlit / Golden / Moonlit moods, draggable lily pads, hover ripples, double-click feed koi, stone splash audio |
| `solar_system` | **Solar System** | Boiling HDR Sun + corona bloom, 8 planets + Earth's Moon, Saturn & Uranus rings with shadows, 2,200 GPU-instanced asteroids, Sun-drag perspective orbiting + scroll zoom |
| `black_hole` | **Black Hole** | Seamless 360° volumetric relativistic accretion disk, billowing 3D dark dust torus, surgical photon ring, Gargantua Gold / Blue Quasar / Crimson Void themes, drag-orbit + scroll zoom |
| `aurora_valley` | **Aurora Valley** | Cached 3-MRT 3D snow-mantled alpine massif, snow-dusted 3D spruce forest, meandering S-curve glacial river, volumetric drifting valley mist, 3 aurora palettes, single-click bare sky aurora excitation (`< 1.4 ms` GPU @ 1080p) |
| `rainy_window` | **Rainy Window** | 5-pass HDR neon bokeh cityscape (adjustable Bokeh Size), 16-strip GPU-binned refracting plano-convex raindrops, glass mist, Tokyo Neon / Warm Amber / Midnight Blue moods, click-to-add-raindrops, stereo rain-on-glass audio |
| `lakeside_campfire` | **Campfire** | 68-step curl-turbulence volumetric flames, alligator-charred logs, 1024×1024 wet/dry PBR river shingle, Milky Way / Moonlit (horizontal-draggable NASA Moon + slender lake reflection) / Faint Aurora moods, lake click ripple, single-click sky meteor, crackling fire + lake audio |
| `fireworks` | **Fireworks** | 3 iconic skylines — **Sydney** (Harbour Bridge + Opera House), **Hong Kong** (Bank of China Tower + Two IFC + HKCEC + Victoria Peak), and **Paris** (golden Eiffel Tower + Arc de Triomphe + Seine) — with GPU-instanced 3D ballistic HDR shells (Chrysanthemum, Golden Willow, Dual-Core Peony, Palm Strobe, Crackling Crossette), firelit smoke, dynamic flash rim-lighting & water reflections, single-click sky launch, stereo burst & crackle audio |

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
- `--log` — write startup & scene-switch timings to `live_wallpaper_suite.log`

## Adding a New Wallpaper (DRY Plugin Pattern)

`TrayFlyout`, `SettingsStore`, `DesktopInputHook`, `SuiteEngine`, and `main.cpp` are 100% data-driven. Adding a new scene takes 4 self-contained steps:

1. **Reserve IDs:** Add a `SceneId` entry in `src/core/wallpaper_scene.h` and a 100-ID block in `src/resource.h` + guarded `#include` in `src/app.rc` + factory declaration in `src/scenes/scene_registry.h/.cpp` + ID in `CMakeLists.txt`'s `SUITE_SCENE_IDS`.
2. **Place HLSL shaders** in `shaders/<id>/` (compilable with `fxc.exe /O3 /Ges`).
3. **Create plugin files** in `src/scenes/<id>/`:
   - `resources.h` & `resources.rc` (plain integer literal IDs in your reserved block)
   - `scene.cmake` (append sources to `SUITE_SCENE_SOURCES`, call `suite_add_cso(...)`, define `SUITE_HAS_<UPPER_ID>`, append `.hlsl`/`.rc` to `SUITE_RC_DEPENDS`)
   - `<name>_scene.cpp` implementing `suite::IWallpaperScene` (`Descriptor()` declares sliders/pills/toggles/hidden keys; `Init`/`Resize`/`UpdateAndRender`/`Shutdown`; optional `StepSimulation`, `HitTestSwallowDrag`, `OnDesktopInput`, and `suite::WasapiAudioEngine`).
4. **Build:** Run `build.bat Release` — CMake automatically precompiles all `.cso` shaders, embeds RCDATA, wires the scene into the 2-row tray switcher, and persists its controls to `settings.ini`.
