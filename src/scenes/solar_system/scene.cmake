# src/scenes/solar_system/scene.cmake
# Self-contained plugin build descriptor for 3D Solar System (with build-time .cso!).

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/solar_system/resources.h
    src/scenes/solar_system/solar_system_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_SOLAR_SYSTEM)

suite_add_cso(SUITE_ALL_CSO_FILES solar_system sky.hlsl      VSMain       vs_5_0 solar_vs_sky)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system sky.hlsl      PSMain       ps_5_0 solar_ps_sky)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system sun.hlsl      VSSun        vs_5_0 solar_vs_sun)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system sun.hlsl      PSSun        ps_5_0 solar_ps_sun)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system sun.hlsl      VSCorona     vs_5_0 solar_vs_corona)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system sun.hlsl      PSCorona     ps_5_0 solar_ps_corona)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system planet.hlsl   VSMain       vs_5_0 solar_vs_planet)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system planet.hlsl   PSMain       ps_5_0 solar_ps_planet)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system ring.hlsl     VSMain       vs_5_0 solar_vs_ring)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system ring.hlsl     PSMain       ps_5_0 solar_ps_ring)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system asteroid.hlsl VSAsteroid   vs_5_0 solar_vs_asteroid)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system asteroid.hlsl PSAsteroid   ps_5_0 solar_ps_asteroid)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system asteroid.hlsl VSBeltDust   vs_5_0 solar_vs_beltdust)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system asteroid.hlsl PSBeltDust   ps_5_0 solar_ps_beltdust)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system orbit.hlsl    VSMain       vs_5_0 solar_vs_orbit)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system orbit.hlsl    PSMain       ps_5_0 solar_ps_orbit)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system post.hlsl     VSMain       vs_5_0 solar_vs_post)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system post.hlsl     PSBrightPass ps_5_0 solar_ps_brightpass)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system post.hlsl     PSBlur       ps_5_0 solar_ps_blur)
suite_add_cso(SUITE_ALL_CSO_FILES solar_system post.hlsl     PSComposite  ps_5_0 solar_ps_composite)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/solar_system/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/solar_system/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/sky.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/sun.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/planet.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/ring.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/asteroid.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/orbit.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/solar_system/post.hlsl"
)
