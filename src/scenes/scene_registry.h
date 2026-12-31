#pragma once

// scenes/scene_registry.h
// Central registry of all compiled wallpaper scenes in LiveWallpaperSuite.
// Phase 2 workers simply add src/scenes/<id>/scene.cmake implementing their
// declared Create<Scene>Scene() factory — ZERO edits needed here!

#include "core/tray_flyout.h"
#include "core/wallpaper_scene.h"

#include <memory>
#include <vector>

namespace suite {

// Per-scene factories (implemented by each scene's .cpp when enabled via SUITE_HAS_*)
#ifdef SUITE_HAS_MOONLIT_SEA
std::unique_ptr<IWallpaperScene> CreateMoonlitSeaScene();
#endif
#ifdef SUITE_HAS_KOI_POND
std::unique_ptr<IWallpaperScene> CreateKoiPondScene();
#endif
#ifdef SUITE_HAS_SOLAR_SYSTEM
std::unique_ptr<IWallpaperScene> CreateSolarSystemScene();
#endif
#ifdef SUITE_HAS_BLACK_HOLE
std::unique_ptr<IWallpaperScene> CreateBlackHoleScene();
#endif
#ifdef SUITE_HAS_AURORA_VALLEY
std::unique_ptr<IWallpaperScene> CreateAuroraValleyScene();
#endif
#ifdef SUITE_HAS_RAINY_WINDOW
std::unique_ptr<IWallpaperScene> CreateRainyWindowScene();
#endif
#ifdef SUITE_HAS_LAKESIDE_CAMPFIRE
std::unique_ptr<IWallpaperScene> CreateLakesideCampfireScene();
#endif
#ifdef SUITE_HAS_FIREWORKS
std::unique_ptr<IWallpaperScene> CreateFireworksScene();
#endif

bool IsSceneAvailable(SceneId id);
SceneId GetDefaultAvailableSceneId();
std::vector<SceneId> GetAvailableSceneIds();
std::unique_ptr<IWallpaperScene> CreateSceneById(SceneId id);
std::vector<SwitcherEntry> BuildSwitcherEntries();

} // namespace suite
