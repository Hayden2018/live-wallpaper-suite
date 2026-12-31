#pragma once

// core/wallpaper_scene.h
// Frozen declarative plugin interface for LiveWallpaperSuite.
// Adding a new dynamic wallpaper requires ONLY implementing IWallpaperScene
// and registering it in scene_registry.cpp — TrayFlyout, SettingsStore,
// DesktopInputHook, SuiteEngine, and main.cpp are 100% data-driven!

#include <d3d11.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace suite {

// Canonical 8-scene order (matches symmetrical 4x2 pill grid: 4 top + 4 bottom)
enum class SceneId : int {
    MoonlitSea       = 0,
    KoiPond          = 1,
    SolarSystem      = 2,
    BlackHole        = 3,
    AuroraValley     = 4,
    RainyWindow      = 5,
    LakesideCampfire = 6,
    Fireworks        = 7,
    Count            = 8
};

inline const char* SceneIdToKey(SceneId id) {
    switch (id) {
    case SceneId::MoonlitSea:       return "moonlit_sea";
    case SceneId::KoiPond:          return "koi_pond";
    case SceneId::SolarSystem:      return "solar_system";
    case SceneId::BlackHole:        return "black_hole";
    case SceneId::AuroraValley:     return "aurora_valley";
    case SceneId::RainyWindow:      return "rainy_window";
    case SceneId::LakesideCampfire: return "lakeside_campfire";
    case SceneId::Fireworks:        return "fireworks";
    default:                        return "lakeside_campfire";
    }
}

inline const wchar_t* SceneIdToShortLabel(SceneId id) {
    switch (id) {
    case SceneId::MoonlitSea:       return L"Moonlit Sea";
    case SceneId::KoiPond:          return L"Koi Pond";
    case SceneId::SolarSystem:      return L"Solar System";
    case SceneId::BlackHole:        return L"Black Hole";
    case SceneId::AuroraValley:     return L"Aurora Valley";
    case SceneId::RainyWindow:      return L"Rainy Window";
    case SceneId::LakesideCampfire: return L"Campfire";
    case SceneId::Fireworks:        return L"Fireworks";
    default:                        return L"Wallpaper";
    }
}

inline bool ParseSceneIdKey(const std::string& key, SceneId& outId) {
    for (int i = 0; i < static_cast<int>(SceneId::Count); ++i) {
        SceneId sid = static_cast<SceneId>(i);
        if (key == SceneIdToKey(sid)) {
            outId = sid;
            return true;
        }
    }
    return false;
}

// Generic parameter bag stored per scene under [Scene.<id>] in settings.ini.
// Sliders store float [0..1], PillGroups store float(index 0..N-1), Toggles store 0.0f/1.0f,
// and hidden persistent keys (CamYaw, CamPitch, CamZoom, MoonPosX, etc.) store raw floats.
struct SceneParams {
    std::unordered_map<std::string, float> values;

    float Get(const std::string& key, float fallback = 0.0f) const {
        auto it = values.find(key);
        return (it != values.end()) ? it->second : fallback;
    }

    int GetInt(const std::string& key, int fallback = 0) const {
        auto it = values.find(key);
        return (it != values.end()) ? static_cast<int>(it->second + (it->second >= 0.0f ? 0.5f : -0.5f)) : fallback;
    }

    bool GetBool(const std::string& key, bool fallback = false) const {
        auto it = values.find(key);
        return (it != values.end()) ? (it->second >= 0.5f) : fallback;
    }

    void Set(const std::string& key, float val) {
        values[key] = val;
    }
};

enum class ControlType {
    PillGroup,
    Slider,
    Toggle,
    ActionButton
};

struct PillOption {
    std::wstring label;
    bool hasDot = false;
    float dotR = 1.0f;
    float dotG = 1.0f;
    float dotB = 1.0f;
};

struct ControlSpec {
    ControlType type = ControlType::Slider;
    std::string key;                 // INI key & SceneParams key (e.g. "FireIntensity")
    std::wstring label;              // Display label (e.g. L"Fire Intensity")
    int cardIndex = 0;               // 0 = Visuals card, 1 = Secondary / Audio card

    // Slider fields
    float defaultVal = 0.5f;         // Also default pill index (0..N-1) or toggle (0/1)
    bool hasCenterDetent = false;    // Magnetic snap at 0.50 with center tick mark
    std::string enabledByToggleKey;  // Optional: dim/disable slider when named toggle is OFF
    std::function<std::wstring(float, const SceneParams&)> formatValue;

    // PillGroup fields
    std::vector<PillOption> options;

    // Toggle fields
    std::wstring onSubtitle;
    std::wstring offSubtitle;
    std::wstring autoMutedSubtitle;  // Shown when Toggle is ON & scene->IsAudioAutoMuted() is true
    bool isAudioToggle = false;      // Marks audio toggle so --sound=off CLI can cleanly silence it

    // Helper builders for concise, readable scene descriptors
    static ControlSpec MakePillGroup(std::string k, std::wstring lbl, int defaultIdx,
                                     std::vector<PillOption> opts, int card = 0) {
        ControlSpec c{};
        c.type = ControlType::PillGroup;
        c.key = std::move(k);
        c.label = std::move(lbl);
        c.defaultVal = static_cast<float>(defaultIdx);
        c.options = std::move(opts);
        c.cardIndex = card;
        return c;
    }

    static ControlSpec MakeSlider(std::string k, std::wstring lbl, float defVal,
                                  bool centerDetent = false, int card = 0,
                                  std::string enabledBy = {},
                                  std::function<std::wstring(float, const SceneParams&)> fmt = nullptr) {
        ControlSpec c{};
        c.type = ControlType::Slider;
        c.key = std::move(k);
        c.label = std::move(lbl);
        c.defaultVal = defVal;
        c.hasCenterDetent = centerDetent;
        c.cardIndex = card;
        c.enabledByToggleKey = std::move(enabledBy);
        c.formatValue = std::move(fmt);
        return c;
    }

    static ControlSpec MakeToggle(std::string k, std::wstring lbl, bool defBool,
                                  std::wstring onSub = {}, std::wstring offSub = {},
                                  std::wstring autoMutedSub = {}, int card = 1, bool audioToggle = false) {
        ControlSpec c{};
        c.type = ControlType::Toggle;
        c.key = std::move(k);
        c.label = std::move(lbl);
        c.defaultVal = defBool ? 1.0f : 0.0f;
        c.onSubtitle = std::move(onSub);
        c.offSubtitle = std::move(offSub);
        c.autoMutedSubtitle = std::move(autoMutedSub);
        c.cardIndex = card;
        c.isAudioToggle = audioToggle;
        return c;
    }

    static ControlSpec MakeActionButton(std::string k, std::wstring lbl, int card = 0) {
        ControlSpec c{};
        c.type = ControlType::ActionButton;
        c.key = std::move(k);
        c.label = std::move(lbl);
        c.cardIndex = card;
        return c;
    }
};

struct HiddenKeySpec {
    std::string key;
    float defaultVal = 0.0f;
};

struct SceneDescriptor {
    SceneId id = SceneId::LakesideCampfire;
    std::string key;                 // "lakeside_campfire"
    std::wstring shortLabel;         // L"Campfire" (for 2-row pill grid)
    std::wstring displayName;        // L"Lakeside Campfire" (for flyout header & tray menu)
    std::wstring interactionHint;    // Footer hint in Card 0
    std::vector<ControlSpec> controls;
    std::vector<HiddenKeySpec> hiddenKeys;
};

inline SceneParams MakeDefaultParams(const SceneDescriptor& desc) {
    SceneParams p;
    for (const auto& c : desc.controls) {
        if (c.type != ControlType::ActionButton) {
            p.Set(c.key, c.defaultVal);
        }
    }
    for (const auto& hk : desc.hiddenKeys) {
        p.Set(hk.key, hk.defaultVal);
    }
    return p;
}

struct SceneInitContext {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    uint32_t width = 1920;
    uint32_t height = 1080;
    float renderScale = 1.0f;
    float taskbarBottomFrac = 0.0f;   // Primary bottom taskbar height / monitor height (0..0.15)
    float taskbarOffsetNdc = 0.0f;    // Signed vertical offset fraction for taskbar-aware framing
    std::wstring shaderDir;           // e.g. "<exeDir>\\shaders\\<scene_key>"
    std::wstring assetDir;            // e.g. "<exeDir>\\assets"
    bool soundForceOff = false;       // Set when --sound=off CLI flag is active
};

enum class DesktopInputType {
    Click,
    DoubleClick,
    DragStart,
    DragMove,
    DragEnd,
    HoverMove,
    Wheel
};

struct DesktopInputEvent {
    DesktopInputType type = DesktopInputType::Click;
    float u = 0.5f;          // Normalized virtual-screen U [0..1]
    float v = 0.5f;          // Normalized virtual-screen V [0..1]
    int dxPx = 0;            // Delta X pixels for DragMove
    int dyPx = 0;            // Delta Y pixels for DragMove
    int wheelDelta = 0;      // Mouse wheel delta for Wheel
    int screenW = 1920;
    int screenH = 1080;
};

class IWallpaperScene {
public:
    virtual ~IWallpaperScene() = default;

    virtual const SceneDescriptor& Descriptor() const = 0;

    // Lifecycle inside SuiteEngine's shared D3D11 device/swapchain
    virtual bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) = 0;
    virtual bool Resize(uint32_t width, uint32_t height, float taskbarBottomFrac, float taskbarOffsetNdc) = 0;
    virtual bool ReloadShaders() = 0;
    virtual void ApplyParams(const SceneParams& params, bool audioSystemPaused) = 0;
    virtual void OnReset(SceneParams& params) = 0;
    // Optional: advance CPU physics/particles/simulation by dtSec WITHOUT GPU rendering
    // (used by headless RenderPreviewPng to fast-forward simulation in <2ms before final draw).
    virtual void StepSimulation(float /*dtSec*/) {}
    virtual void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                                 uint32_t outW, uint32_t outH,
                                 float dtSec, float elapsedSec) = 0;
    virtual void Shutdown() = 0;

    // Input hooks (HitTestSwallowDrag is called from WH_MOUSE_LL thread — must be fast & thread-safe!)
    virtual bool HitTestSwallowDrag(float /*u*/, float /*v*/, int /*screenW*/, int /*screenH*/) const { return false; }
    virtual bool WantsWheel() const { return false; }
    virtual bool WantsHover() const { return false; }
    virtual void OnDesktopInput(const DesktopInputEvent& /*ev*/, SceneParams& /*params*/, bool& /*outParamsDirty*/) {}
    virtual void OnAction(const std::string& /*actionKey*/, SceneParams& /*params*/, bool& /*outParamsDirty*/) {}

    // Optional audio & preview CLI hooks
    virtual void SetAudioSystemPaused(bool /*paused*/) {}
    virtual bool IsAudioAutoMuted() const { return false; }
    virtual void HandlePreviewArgs(const std::vector<std::wstring>& /*args*/, SceneParams& /*params*/) {}
};

using SceneFactoryFn = std::function<std::unique_ptr<IWallpaperScene>()>;

} // namespace suite
