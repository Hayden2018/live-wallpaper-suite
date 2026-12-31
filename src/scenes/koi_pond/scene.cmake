# src/scenes/koi_pond/scene.cmake
# Self-contained plugin build descriptor for 3D Koi Pond.

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/koi_pond/resources.h
    src/scenes/koi_pond/koi_pond_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_KOI_POND)

suite_add_cso(SUITE_ALL_CSO_FILES koi_pond bed.hlsl      VSMain    vs_5_0 koi_vs_bed)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond bed.hlsl      PSMain    ps_5_0 koi_ps_bed)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond koi.hlsl      VSMain    vs_5_0 koi_vs_koi)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond koi.hlsl      PSMain    ps_5_0 koi_ps_koi)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond water.hlsl    VSMain    vs_5_0 koi_vs_water)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond water.hlsl    PSMain    ps_5_0 koi_ps_water)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond flora.hlsl    VSLilyPad vs_5_0 koi_vs_pad)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond flora.hlsl    PSLilyPad ps_5_0 koi_ps_pad)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond flora.hlsl    VSProp    vs_5_0 koi_vs_prop)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond flora.hlsl    PSProp    ps_5_0 koi_ps_prop)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond dof_blur.hlsl    VSMain    vs_5_0 koi_vs_dof)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond dof_blur.hlsl    PSMain    ps_5_0 koi_ps_dof)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond bed_dynamic.hlsl VSMain    vs_5_0 koi_vs_bed_dyn)
suite_add_cso(SUITE_ALL_CSO_FILES koi_pond bed_dynamic.hlsl PSMain    ps_5_0 koi_ps_bed_dyn)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/koi_pond/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/koi_pond/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/koi_pond/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/koi_pond/bed.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/koi_pond/koi.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/koi_pond/water.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/koi_pond/flora.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/koi_pond/dof_blur.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/koi_pond/bed_dynamic.hlsl"
)
