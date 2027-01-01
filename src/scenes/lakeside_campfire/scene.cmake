# src/scenes/lakeside_campfire/scene.cmake
# Self-contained plugin build descriptor for Lakeside Campfire (v5).

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/lakeside_campfire/resources.h
    src/scenes/lakeside_campfire/campfire_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_LAKESIDE_CAMPFIRE)

suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire backdrop.hlsl     VSBackdrop        vs_5_0 campfire_vs_backdrop)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire backdrop.hlsl     PSBackdrop        ps_5_0 campfire_ps_backdrop)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire backdrop.hlsl     PSBakeBackdrop    ps_5_0 campfire_ps_bake_backdrop)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire backdrop.hlsl     PSBakeReflEnv     ps_5_0 campfire_ps_bake_refl)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire campfire_geo.hlsl VSCampfireGeo     vs_5_0 campfire_vs_geo)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire campfire_geo.hlsl PSCampfireGeo     ps_5_0 campfire_ps_geo)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire flames.hlsl       VSFlames          vs_5_0 campfire_vs_flames)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire flames.hlsl       PSFlames          ps_5_0 campfire_ps_flames)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire flames.hlsl       PSFlamesComposite ps_5_0 campfire_ps_flames_comp)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire particles.hlsl    VSParticles   vs_5_0 campfire_vs_particles)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire particles.hlsl    PSSparks      ps_5_0 campfire_ps_sparks)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire particles.hlsl    PSSmoke       ps_5_0 campfire_ps_smoke)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire post.hlsl         VSPost        vs_5_0 campfire_vs_post)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire post.hlsl         PSBrightPass  ps_5_0 campfire_ps_brightpass)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire post.hlsl         PSBlur        ps_5_0 campfire_ps_blur)
suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire post.hlsl         PSComposite   ps_5_0 campfire_ps_composite)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/lakeside_campfire/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/lakeside_campfire/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/lakeside_campfire/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/lakeside_campfire/backdrop.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/lakeside_campfire/campfire_geo.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/lakeside_campfire/flames.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/lakeside_campfire/particles.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/lakeside_campfire/post.hlsl"
)
