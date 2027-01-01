# Live Wallpaper Suite

A lightweight, interactive live wallpaper collection for **Windows 10/11** — featuring **8 scenes** you can switch between in a single click from a clean Windows 11 system tray menu.

![Live Wallpaper Suite — All 8 Interactive Scenes](docs/showcase.jpg)

> **Quick Start:** Download `LiveWallpaperSuite.exe` from the [latest release](https://github.com/Hayden2018/live-wallpaper-suite/releases/latest) and run it directly — or **[watch the 45-second 1080p60 demo on YouTube](https://youtu.be/ftFJXwzqnf0)**. Right-click or left-click the system tray icon to switch scenes and customize settings.

- **Instant Switching & Pause:** Swap wallpapers effortlessly from the tray flyout, tweak per-scene moods, sliders, and ambient sound, or hit **Stop / Resume** anytime to return to your regular desktop wallpaper.
- **Interactive Desktop:** Drag the moon, orbit the solar system or black hole, push floating lily pads, feed koi, trigger shooting stars, brighten the aurora, or launch fireworks — all without interfering with your desktop icons or selection box.
- **Built for Efficiency:** Automatically pauses at 0% GPU and audio usage whenever your desktop is covered, locked, or the display turns off, and auto-ducks audio when other apps play sound. Every scene runs well under **`0.60 ms`** at 1080p on an RTX 4090 and stays smooth even on integrated graphics.
- **Minimal Native Footprint:** Written from scratch in **C++20, Win32, and Direct3D 11** and packed into a **single ~4.2 MiB zero-dependency executable** — no installer, no background web engine, and no external assets required.

## Included Wallpapers

| Wallpaper | Description |
|---|---|
| **Moonlit Sea** | A tranquil night ocean beneath a detailed full moon and drifting silver-lined clouds, with moonlight shimmering across the waves. Drag the moon anywhere in the sky and toggle gentle ocean wave ambience. |
| **Koi Pond** | A crystal-clear top-down pond with swimming koi, floating lily pads, lotus blossoms, and switchable river-sand or dark-pebble beds under sunlit, golden-hour, or moonlit lighting. Drag lily pads to bump others aside, ripple the water on click or hover, double-click to feed the koi, and toggle pebble-splash sound effects. |
| **Solar System** | A living miniature solar system with a glowing Sun, all eight planets, Earth's Moon, ringed Saturn and Uranus, a drifting asteroid belt, and a starry Milky Way backdrop. Drag the Sun to change perspective, scroll to zoom in or out, adjust orbital speed, and toggle orbit rings. |
| **Black Hole** | A glowing accretion disk bent by gravity around a dark event horizon, wrapped in swirling dust lanes and a crisp ring of light. Choose between Gargantua Gold, Blue Quasar, and Crimson Void themes, drag to orbit freely, and scroll to zoom. |
| **Aurora Valley** | Shimmering northern lights dancing over snow-capped alpine peaks, a winter pine forest, and a winding glacial river reflecting the sky. Switch between three aurora color palettes and click the night sky to spark brighter waves of aurora. |
| **Rainy Window** | Soft, dreamy city lights glowing through a misty night windowpane traced with falling raindrops. Pick from Tokyo Neon, Warm Amber, or Midnight Blue moods, adjust bokeh blur size, click the glass to add raindrops, and toggle stereo rain-on-glass audio. |
| **Campfire** | A cozy crackling campfire along a quiet mountain lake, casting warm firelight over glistening shoreline pebbles beneath a Milky Way, moonlit sky, or faint aurora. Drag the moon horizontally in Moonlit mode, click the lake for ripples, click the sky for shooting stars, and toggle crackling fire ambience. |
| **Fireworks** | Festive fireworks bursting across the night sky above three iconic city skylines — **Sydney**, **Hong Kong**, or **Paris** — resting cleanly above the taskbar. Tune launch intensity, click anywhere in the sky to set off an instant firework, and toggle stereo firework sound effects. |

## Video Demo

[![Watch Live Wallpaper Suite 1080p60 Showcase on YouTube](docs/video_preview.jpg)](https://youtu.be/ftFJXwzqnf0)

## 1080p Performance

Every wallpaper is tuned to stay **well under `0.60 ms` per frame at 1920×1080** so it uses minimal power even during continuous desktop viewing.

Measured at `1920×1080` (60 steady-state frames per scene, hardware GPU timestamps on an **NVIDIA GeForce RTX 4090**):

| Wallpaper | Min (ms) | Median (ms) | Avg (ms) | P95 (ms) |
|---|---:|---:|---:|---:|
| **Solar System** | `0.089` | **`0.092`** | `0.141` | `0.282` |
| **Fireworks** | `0.098` | **`0.106`** | `0.164` | `0.365` |
| **Moonlit Sea** | `0.172` | **`0.174`** | `0.203` | `0.258` |
| **Rainy Window** | `0.184` | **`0.193`** | `0.254` | `0.439` |
| **Black Hole** | `0.227` | **`0.242`** | `0.274` | `0.412` |
| **Aurora Valley** | `0.239` | **`0.263`** | `0.288` | `0.390` |
| **Koi Pond** | `0.306` | **`0.311`** | `0.451` | `0.756` |
| **Campfire** | `0.342` | **`0.369`** | `0.427` | `0.616` |

## Building from Source

Requires Visual Studio 2022+ C++ Build Tools (x64), CMake 3.20+, Ninja, and the Windows 10/11 SDK (`fxc.exe`).

```bat
build.bat Release
```

Output: `build\LiveWallpaperSuite.exe` (completely standalone — move or run it from anywhere).

## Adding a New Wallpaper

The tray UI, settings storage, desktop input hook, and engine are all data-driven, so adding a new scene takes 4 self-contained steps:

1. **Register the scene:** Add an entry to `SceneId` in `src/core/wallpaper_scene.h`, reserve a 100-ID block in `src/resource.h`, include its `.rc` in `src/app.rc`, register its factory in `src/scenes/scene_registry.h/.cpp`, and add its ID to `SUITE_SCENE_IDS` in `CMakeLists.txt`.
2. **Add HLSL shaders** under `shaders/<id>/`.
3. **Implement the scene** under `src/scenes/<id>/` (`resources.h`, `resources.rc`, `scene.cmake`, and `<name>_scene.cpp` implementing `suite::IWallpaperScene`).
4. **Build:** Run `build.bat Release` — CMake automatically precompiles and embeds the shaders, adds the scene to the tray switcher, and persists its controls to `settings.ini`.

## License

MIT License — see [LICENSE](LICENSE).
