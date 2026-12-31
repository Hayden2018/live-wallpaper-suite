# src/scenes/fireworks/scene.cmake
# Self-contained plugin build descriptor for New Year Fireworks (8th scene!).

list(APPEND SUITE_SCENE_SOURCES
    src/scenes/fireworks/resources.h
    src/scenes/fireworks/fireworks_scene.cpp
)

list(APPEND SUITE_SCENE_DEFINES SUITE_HAS_FIREWORKS)

suite_add_cso(SUITE_ALL_CSO_FILES fireworks skyline.hlsl   VSFullscreen vs_5_0 fireworks_vs_fullscreen)
suite_add_cso(SUITE_ALL_CSO_FILES fireworks skyline.hlsl   PSSkyline    ps_5_0 fireworks_ps_skyline)
suite_add_cso(SUITE_ALL_CSO_FILES fireworks particles.hlsl VSParticles  vs_5_0 fireworks_vs_particles)
suite_add_cso(SUITE_ALL_CSO_FILES fireworks particles.hlsl PSSparks     ps_5_0 fireworks_ps_sparks)
suite_add_cso(SUITE_ALL_CSO_FILES fireworks particles.hlsl PSSmoke      ps_5_0 fireworks_ps_smoke)
suite_add_cso(SUITE_ALL_CSO_FILES fireworks post.hlsl      PSBrightPass ps_5_0 fireworks_ps_brightpass)
suite_add_cso(SUITE_ALL_CSO_FILES fireworks post.hlsl      PSBlur       ps_5_0 fireworks_ps_blur)
suite_add_cso(SUITE_ALL_CSO_FILES fireworks post.hlsl      PSComposite  ps_5_0 fireworks_ps_composite)

list(APPEND SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/scenes/fireworks/resources.h"
    "${CMAKE_SOURCE_DIR}/src/scenes/fireworks/resources.rc"
    "${CMAKE_SOURCE_DIR}/shaders/fireworks/common.hlsli"
    "${CMAKE_SOURCE_DIR}/shaders/fireworks/skyline.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/fireworks/particles.hlsl"
    "${CMAKE_SOURCE_DIR}/shaders/fireworks/post.hlsl"
)
