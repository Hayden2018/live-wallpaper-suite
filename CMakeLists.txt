cmake_minimum_required(VERSION 3.20)
project(LiveWallpaperSuite LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build-time HLSL -> DXBC (.cso) precompilation via Windows SDK fxc.exe
# Gives every scene < 0.3s cold startup + full /O3 GPU shader performance!
find_program(FXC_EXECUTABLE fxc REQUIRED)
set(SUITE_CSO_DIR "${CMAKE_BINARY_DIR}/cso")
file(MAKE_DIRECTORY "${SUITE_CSO_DIR}")

# DRY helper for every scene's scene.cmake:
#   suite_add_cso(OUT_LIST_VAR <scene_id> <hlsl_rel_to_scene_shader_dir> <entry> <profile> <cso_basename>)
# Example:
#   suite_add_cso(SUITE_ALL_CSO_FILES lakeside_campfire backdrop.hlsl PSBackdrop ps_5_0 campfire_ps_backdrop)
# Optional extra dependencies (e.g. scene's common.hlsli) are added automatically if present.
function(suite_add_cso out_list_var scene_id hlsl_file entry profile cso_name)
    set(scene_shader_dir "${CMAKE_SOURCE_DIR}/shaders/${scene_id}")
    set(in_hlsl "${scene_shader_dir}/${hlsl_file}")
    set(out_cso "${SUITE_CSO_DIR}/${cso_name}.cso")
    set(deps "${in_hlsl}")
    if(EXISTS "${scene_shader_dir}/common.hlsli")
        list(APPEND deps "${scene_shader_dir}/common.hlsli")
    endif()
    add_custom_command(
        OUTPUT "${out_cso}"
        COMMAND "${FXC_EXECUTABLE}" /nologo /T ${profile} /E ${entry} /O3 /Ges /Qstrip_reflect /Qstrip_debug /I "${scene_shader_dir}" /Fo "${out_cso}" "${in_hlsl}"
        DEPENDS ${deps}
        COMMENT "FXC [${scene_id}] ${hlsl_file} (${entry}) -> ${cso_name}.cso"
        VERBATIM
    )
    list(APPEND ${out_list_var} "${out_cso}")
    set(${out_list_var} "${${out_list_var}}" PARENT_SCOPE)
endfunction()

set(SUITE_ALL_CSO_FILES "")
set(SUITE_SCENE_SOURCES "")
set(SUITE_SCENE_DEFINES "")
set(SUITE_RC_DEPENDS
    "${CMAKE_SOURCE_DIR}/assets/app_icon.ico"
    "${CMAKE_SOURCE_DIR}/assets/moon_nasa.jpg"
)
set(SUITE_SHADER_COPY_SCENES "")

# Auto-include every ported scene in canonical order (collision-free plugin architecture!)
set(SUITE_SCENE_IDS
    moonlit_sea
    koi_pond
    solar_system
    black_hole
    aurora_valley
    rainy_window
    lakeside_campfire
    fireworks
)
foreach(sid IN LISTS SUITE_SCENE_IDS)
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/scenes/${sid}/scene.cmake")
        include("${CMAKE_SOURCE_DIR}/src/scenes/${sid}/scene.cmake")
        list(APPEND SUITE_SHADER_COPY_SCENES "${sid}")
    endif()
endforeach()

add_custom_target(suite_precompiled_shaders DEPENDS ${SUITE_ALL_CSO_FILES})

list(APPEND SUITE_RC_DEPENDS ${SUITE_ALL_CSO_FILES})
set_source_files_properties(src/app.rc PROPERTIES
    OBJECT_DEPENDS "${SUITE_RC_DEPENDS}"
)

add_executable(LiveWallpaperSuite WIN32
    src/main.cpp
    src/resource.h
    src/app.rc
    src/core/wallpaper_scene.h
    src/core/d3d_utils.h
    src/core/d3d_utils.cpp
    src/core/desktop_host.h
    src/core/desktop_host.cpp
    src/core/desktop_input.h
    src/core/desktop_input.cpp
    src/core/wasapi_audio.h
    src/core/wasapi_audio.cpp
    src/core/settings_store.h
    src/core/settings_store.cpp
    src/core/tray_flyout.h
    src/core/tray_flyout.cpp
    src/core/suite_engine.h
    src/core/suite_engine.cpp
    src/scenes/scene_registry.h
    src/scenes/scene_registry.cpp
    ${SUITE_SCENE_SOURCES}
)

add_dependencies(LiveWallpaperSuite suite_precompiled_shaders)

target_include_directories(LiveWallpaperSuite PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${SUITE_CSO_DIR}"
)

target_compile_definitions(LiveWallpaperSuite PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    ${SUITE_SCENE_DEFINES}
)

if(MSVC)
    target_compile_options(LiveWallpaperSuite PRIVATE /W4 /EHsc /permissive- /utf-8)
    # Link MSVC runtime statically so LiveWallpaperSuite.exe runs 100% standalone on Win 10/11
    set_property(TARGET LiveWallpaperSuite PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

target_link_libraries(LiveWallpaperSuite PRIVATE
    user32
    gdi32
    shell32
    dwmapi
    d3d11
    dxgi
    dcomp
    d3dcompiler
    d2d1
    dwrite
    wtsapi32
    ole32
    oleacc
    windowscodecs
    comctl32
    uxtheme
    avrt
    mmdevapi
)

# Copy scene HLSL folders next to exe for live Reload Shaders convenience (RCDATA is always primary/fallback)
foreach(sid IN LISTS SUITE_SHADER_COPY_SCENES)
    if(EXISTS "${CMAKE_SOURCE_DIR}/shaders/${sid}")
        add_custom_command(TARGET LiveWallpaperSuite POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:LiveWallpaperSuite>/shaders/${sid}"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/shaders/${sid}"
                "$<TARGET_FILE_DIR:LiveWallpaperSuite>/shaders/${sid}"
        )
    endif()
endforeach()
