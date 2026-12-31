// scenes/scene_registry.cpp
// Central collision-free registry wiring all compiled scenes in canonical order.

#include "scenes/scene_registry.h"

namespace suite {

bool IsSceneAvailable(SceneId id) {
    switch (id) {
#ifdef SUITE_HAS_MOONLIT_SEA
    case SceneId::MoonlitSea:       return true;
#endif
#ifdef SUITE_HAS_KOI_POND
    case SceneId::KoiPond:          return true;
#endif
#ifdef SUITE_HAS_SOLAR_SYSTEM
    case SceneId::SolarSystem:      return true;
#endif
#ifdef SUITE_HAS_BLACK_HOLE
    case SceneId::BlackHole:        return true;
#endif
#ifdef SUITE_HAS_AURORA_VALLEY
    case SceneId::AuroraValley:     return true;
#endif
#ifdef SUITE_HAS_RAINY_WINDOW
    case SceneId::RainyWindow:      return true;
#endif
#ifdef SUITE_HAS_LAKESIDE_CAMPFIRE
    case SceneId::LakesideCampfire: return true;
#endif
#ifdef SUITE_HAS_FIREWORKS
    case SceneId::Fireworks:        return true;
#endif
    default:                        return false;
    }
}

std::vector<SceneId> GetAvailableSceneIds() {
    std::vector<SceneId> out;
    for (int i = 0; i < static_cast<int>(SceneId::Count); ++i) {
        SceneId sid = static_cast<SceneId>(i);
        if (IsSceneAvailable(sid)) out.push_back(sid);
    }
    return out;
}

SceneId GetDefaultAvailableSceneId() {
    if (IsSceneAvailable(SceneId::LakesideCampfire)) return SceneId::LakesideCampfire;
    auto avail = GetAvailableSceneIds();
    return avail.empty() ? SceneId::LakesideCampfire : avail.front();
}

std::unique_ptr<IWallpaperScene> CreateSceneById(SceneId id) {
    switch (id) {
#ifdef SUITE_HAS_MOONLIT_SEA
    case SceneId::MoonlitSea:       return CreateMoonlitSeaScene();
#endif
#ifdef SUITE_HAS_KOI_POND
    case SceneId::KoiPond:          return CreateKoiPondScene();
#endif
#ifdef SUITE_HAS_SOLAR_SYSTEM
    case SceneId::SolarSystem:      return CreateSolarSystemScene();
#endif
#ifdef SUITE_HAS_BLACK_HOLE
    case SceneId::BlackHole:        return CreateBlackHoleScene();
#endif
#ifdef SUITE_HAS_AURORA_VALLEY
    case SceneId::AuroraValley:     return CreateAuroraValleyScene();
#endif
#ifdef SUITE_HAS_RAINY_WINDOW
    case SceneId::RainyWindow:      return CreateRainyWindowScene();
#endif
#ifdef SUITE_HAS_LAKESIDE_CAMPFIRE
    case SceneId::LakesideCampfire: return CreateLakesideCampfireScene();
#endif
#ifdef SUITE_HAS_FIREWORKS
    case SceneId::Fireworks:        return CreateFireworksScene();
#endif
    default:                        return nullptr;
    }
}

std::vector<SwitcherEntry> BuildSwitcherEntries() {
    std::vector<SwitcherEntry> entries;
    entries.reserve(static_cast<size_t>(SceneId::Count));
    for (int i = 0; i < static_cast<int>(SceneId::Count); ++i) {
        SceneId sid = static_cast<SceneId>(i);
        entries.push_back({sid, SceneIdToShortLabel(sid), IsSceneAvailable(sid)});
    }
    return entries;
}

} // namespace suite
