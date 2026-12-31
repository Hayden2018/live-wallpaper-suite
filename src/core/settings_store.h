#pragma once

// core/settings_store.h
// Unified INI persistence for LiveWallpaperSuite:
//   [General] ActiveScene, FPS
//   [Scene.<key>] all declared controls & hidden persistent keys

#include "core/wallpaper_scene.h"

#include <string>

namespace suite {

struct GeneralSettings {
    SceneId activeScene = SceneId::LakesideCampfire;
    int targetFps = 60;
};

GeneralSettings LoadGeneralSettings(const std::wstring& iniPath, SceneId fallbackScene);
void SaveGeneralSettings(const std::wstring& iniPath, const GeneralSettings& gen);

SceneParams LoadSceneParams(const std::wstring& iniPath, const SceneDescriptor& desc);
void SaveSceneParams(const std::wstring& iniPath, const SceneDescriptor& desc, const SceneParams& params);

} // namespace suite
