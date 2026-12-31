# src/scenes/rainy_window/scene.cmake
# Self-contained plugin build descriptor for Rainy Night Windowpane (v4).

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/rainy_window/resources.h
    src/scenes/rainy_window/rainy_window_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_RAINY_WINDOW)

suite_add_cso(SUITE_ALL_CSO_FILES rainy_window city_scene.hlsl   VSMain vs_5_0 rainy_vs_quad)
suite_add_cso(SUITE_ALL_CSO_FILES rainy_window city_scene.hlsl   PSMain ps_5_0 rainy_ps_city)
suite_add_cso(SUITE_ALL_CSO_FILES rainy_window bokeh_blur.hlsl   PSMain ps_5_0 rainy_ps_bokeh)
suite_add_cso(SUITE_ALL_CSO_FILES rainy_window mist_blur.hlsl    PSMain ps_5_0 rainy_ps_mist)
suite_add_cso(SUITE_ALL_CSO_FILES rainy_window window_glass.hlsl PSMain ps_5_0 rainy_ps_glass)
suite_add_cso(SUITE_ALL_CSO_FILES rainy_window composite.hlsl    PSMain ps_5_0 rainy_ps_composite)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/rainy_window/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/rainy_window/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/rainy_window/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/rainy_window/city_scene.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/rainy_window/bokeh_blur.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/rainy_window/mist_blur.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/rainy_window/window_glass.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/rainy_window/composite.hlsl"
)
