# src/scenes/moonlit_sea/scene.cmake
# Self-contained plugin build descriptor for Moonlit Sea.

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/moonlit_sea/resources.h
    src/scenes/moonlit_sea/moonlit_sea_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_MOONLIT_SEA)

suite_add_cso(SUITE_ALL_CSO_FILES moonlit_sea sky_cache.hlsl   VSMain vs_5_0 moonlit_vs_quad)
suite_add_cso(SUITE_ALL_CSO_FILES moonlit_sea sky_cache.hlsl   PSMain ps_5_0 moonlit_ps_sky_cache)
suite_add_cso(SUITE_ALL_CSO_FILES moonlit_sea moonlit_sea.hlsl PSMain ps_5_0 moonlit_ps_ocean)
suite_add_cso(SUITE_ALL_CSO_FILES moonlit_sea composite.hlsl   PSMain ps_5_0 moonlit_ps_composite)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/moonlit_sea/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/moonlit_sea/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/moonlit_sea/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/moonlit_sea/sky_cache.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/moonlit_sea/moonlit_sea.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/moonlit_sea/composite.hlsl"
)
