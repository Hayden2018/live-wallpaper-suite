# src/scenes/black_hole/scene.cmake
# Self-contained plugin build descriptor for Gravitational Black Hole (v4).

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/black_hole/resources.h
    src/scenes/black_hole/black_hole_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_BLACK_HOLE)

suite_add_cso(SUITE_ALL_CSO_FILES black_hole blackhole.hlsl VSMain         vs_5_0 bh_vs_blackhole)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole blackhole.hlsl PSMain         ps_5_0 bh_ps_blackhole)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole blackhole.hlsl PSBakeGeodesic ps_5_0 bh_ps_bake)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole blackhole.hlsl PSDynamic      ps_5_0 bh_ps_dynamic)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole post.hlsl      VSMain         vs_5_0 bh_vs_post)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole post.hlsl      PSBrightPass ps_5_0 bh_ps_brightpass)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole post.hlsl      PSDownsample ps_5_0 bh_ps_downsample)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole post.hlsl      PSBlur       ps_5_0 bh_ps_blur)
suite_add_cso(SUITE_ALL_CSO_FILES black_hole post.hlsl      PSComposite  ps_5_0 bh_ps_composite)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/black_hole/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/black_hole/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/black_hole/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/black_hole/blackhole.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/black_hole/post.hlsl"
)
