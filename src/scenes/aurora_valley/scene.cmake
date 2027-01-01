# src/scenes/aurora_valley/scene.cmake
# Self-contained plugin build descriptor for Aurora Valley (sub-0.50ms cached G-buffer + half-res aurora).

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/aurora_valley/resources.h
    src/scenes/aurora_valley/aurora_valley_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_AURORA_VALLEY)

suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley post.hlsl         VSMain           vs_5_0 aurora_vs_fullscreen)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley aurora_sky.hlsl   PSMainEnv        ps_5_0 aurora_ps_sky_env)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley aurora_sky.hlsl   PSMainStarCache  ps_5_0 aurora_ps_star_cache)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley aurora_sky.hlsl   PSMainAuroraHalf ps_5_0 aurora_ps_aurora_half)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley valley_scene.hlsl PSMainBake       ps_5_0 aurora_ps_valley_bake)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley valley_scene.hlsl PSMainDynamic    ps_5_0 aurora_ps_valley_dyn)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley post.hlsl         PSBrightPass     ps_5_0 aurora_ps_brightpass)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley post.hlsl         PSBlur           ps_5_0 aurora_ps_blur)
suite_add_cso(SUITE_ALL_CSO_FILES aurora_valley post.hlsl         PSComposite      ps_5_0 aurora_ps_composite)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/aurora_valley/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/aurora_valley/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/aurora_valley/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/aurora_valley/aurora_sky.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/aurora_valley/valley_scene.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/aurora_valley/post.hlsl"
)
