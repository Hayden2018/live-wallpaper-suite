// core/settings_store.cpp
// Unified INI persistence for LiveWallpaperSuite.

#include "core/settings_store.h"
#include "core/d3d_utils.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>

namespace suite {

namespace {

float ReadIniFloat(const std::wstring& ini, const std::wstring& section, const std::wstring& key, float defVal) {
    wchar_t buf[64]{}, defBuf[64]{};
    swprintf_s(defBuf, L"%.4f", defVal);
    GetPrivateProfileStringW(section.c_str(), key.c_str(), defBuf, buf, 64, ini.c_str());
    return static_cast<float>(_wtof(buf));
}

void WriteIniFloat(const std::wstring& ini, const std::wstring& section, const std::wstring& key, float val) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"%.4f", val);
    WritePrivateProfileStringW(section.c_str(), key.c_str(), buf, ini.c_str());
}

std::wstring SceneSectionName(const SceneDescriptor& desc) {
    return L"Scene." + Utf8ToWide(desc.key);
}

} // namespace

GeneralSettings LoadGeneralSettings(const std::wstring& iniPath, SceneId fallbackScene) {
    GeneralSettings g{};
    g.activeScene = fallbackScene;

    wchar_t sceneBuf[64]{};
    std::wstring defScene = Utf8ToWide(SceneIdToKey(fallbackScene));
    GetPrivateProfileStringW(L"General", L"ActiveScene", defScene.c_str(), sceneBuf, 64, iniPath.c_str());
    SceneId parsed = fallbackScene;
    if (ParseSceneIdKey(WideToUtf8(sceneBuf), parsed)) {
        g.activeScene = parsed;
    }

    int fps = GetPrivateProfileIntW(L"General", L"FPS", 60, iniPath.c_str());
    if (fps >= 1 && fps <= 120) g.targetFps = fps;
    return g;
}

void SaveGeneralSettings(const std::wstring& iniPath, const GeneralSettings& gen) {
    std::wstring sceneKey = Utf8ToWide(SceneIdToKey(gen.activeScene));
    WritePrivateProfileStringW(L"General", L"ActiveScene", sceneKey.c_str(), iniPath.c_str());
    wchar_t fpsBuf[32]{};
    swprintf_s(fpsBuf, L"%d", gen.targetFps);
    WritePrivateProfileStringW(L"General", L"FPS", fpsBuf, iniPath.c_str());
}

SceneParams LoadSceneParams(const std::wstring& iniPath, const SceneDescriptor& desc) {
    SceneParams p = MakeDefaultParams(desc);
    const std::wstring sec = SceneSectionName(desc);

    for (const auto& c : desc.controls) {
        if (c.type == ControlType::ActionButton) continue;
        std::wstring k = Utf8ToWide(c.key);
        float v = ReadIniFloat(iniPath, sec, k, c.defaultVal);
        if (c.type == ControlType::Slider) {
            v = std::clamp(v, 0.0f, 1.0f);
        } else if (c.type == ControlType::Toggle) {
            v = (v >= 0.5f) ? 1.0f : 0.0f;
        } else if (c.type == ControlType::PillGroup && !c.options.empty()) {
            int idx = std::clamp(static_cast<int>(v + 0.5f), 0, static_cast<int>(c.options.size()) - 1);
            v = static_cast<float>(idx);
        }
        p.Set(c.key, v);
    }

    for (const auto& hk : desc.hiddenKeys) {
        std::wstring k = Utf8ToWide(hk.key);
        float v = ReadIniFloat(iniPath, sec, k, hk.defaultVal);
        p.Set(hk.key, v);
    }
    return p;
}

void SaveSceneParams(const std::wstring& iniPath, const SceneDescriptor& desc, const SceneParams& params) {
    const std::wstring sec = SceneSectionName(desc);
    for (const auto& c : desc.controls) {
        if (c.type == ControlType::ActionButton) continue;
        WriteIniFloat(iniPath, sec, Utf8ToWide(c.key), params.Get(c.key, c.defaultVal));
    }
    for (const auto& hk : desc.hiddenKeys) {
        WriteIniFloat(iniPath, sec, Utf8ToWide(hk.key), params.Get(hk.key, hk.defaultVal));
    }
}

} // namespace suite
