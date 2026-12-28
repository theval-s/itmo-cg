cmake_minimum_required(VERSION 3.30)
project(itmo_cg)

set(CMAKE_CXX_STANDARD 23)
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()


# Platform-agnostic sources: engine core, scene components, RHI interface,
# and the deferred renderer. None of these include a backend header.
add_executable(itmo_cg main.cpp
        game/game.cpp
        game/components/triangle_component.cpp
        game/components/paddle_component.cpp
        game/components/ball_component.cpp
        game/components/3d/mesh_component.cpp
        game/components/3d/planet_component.cpp
        game/components/camera_component.cpp
        game/components/3d/paddle_3d_component.cpp
        game/components/3d/ball_3d_component.cpp
        game/utils/geometry_generator.cpp
        game/utils/image_loader.cpp
        game/utils/dds_loader.cpp
        game/components/3d/model_component.cpp
        game/components/3d/katamari_player_component.cpp
        game/components/3d/textured_model_component.cpp
        game/components/3d/lit_model_component.cpp
        game/components/3d/moving_model_component.cpp
        game/components/3d/scene_component.cpp
        game/components/3d/shadow_map_component.cpp
        game/components/3d/lights/directional_light_component.cpp
        game/components/3d/lights/point_light_component.cpp
        game/components/3d/lights/moving_point_light_component.cpp
        game/components/3d/light_shooter_component.cpp
        game/components/3d/lit_mesh_component.cpp
        game/components/3d/lights/spot_light_component.cpp
        game/components/3d/particle_system_component.cpp
        game/rendering/gbuffer.cpp
        game/rendering/rendering_system.cpp
        game/rendering/voxrtgi/voxel_gi.cpp
        game/rendering/voxrtgi/benchmark.cpp
        game/rendering/voxrtgi/view_switcher.cpp
        game/rendering/voxrtgi/stats_overlay.cpp
        game/rendering/voxrtgi/sun_control.cpp
        external/Delegates.cpp
        external/InputDevice.cpp          # platform-neutral key/mouse state; fed by the Display
)

target_include_directories(itmo_cg PRIVATE external game)

# ---- Platform + graphics backend selection (the RHI seam) ----
# Each platform provides a Display (game/platforms/<os>/) and a GraphicsDevice (game/rhi/<api>/).
if(WIN32)
    target_sources(itmo_cg PRIVATE
            game/platforms/win32/display_win32.cpp
            game/rhi/d3d11/d3d11_device.cpp
            game/rhi/d3d11/d3d11_command_list.cpp
            game/rhi/d3d11/d3d11_state_cache.cpp
    )
    target_link_libraries(itmo_cg d3d11 dxgi d3dcompiler)
    # stupid windows stuff
    target_compile_definitions(itmo_cg PRIVATE NOMINMAX)
elseif(APPLE)
    target_sources(itmo_cg PRIVATE
            game/platforms/macos/display_mac.cpp
            game/platforms/macos/metal_cpp.cpp
            game/rhi/metal/metal_device.cpp
            game/rhi/metal/metal_command_list.cpp
            game/rhi/metal/metal4_command_list.cpp
    )
    target_include_directories(itmo_cg PRIVATE external/metal-cpp-main external/metal-cpp-extensions)
    target_link_libraries(itmo_cg "-framework Foundation" "-framework AppKit"
                                  "-framework QuartzCore" "-framework Metal")

    # Precompiled shaders: shaders/metal/X.metal -> X.metallib next to it
    execute_process(COMMAND xcrun -sdk macosx -f metal RESULT_VARIABLE METAL_NOT_FOUND
                    OUTPUT_QUIET ERROR_QUIET)
    if(METAL_NOT_FOUND)
        message(WARNING "Metal toolchain not found: shaders compile at runtime only "
                        "(xcodebuild -downloadComponent MetalToolchain)")
    else()
        message(STATUS "Compiling .metal shaders")
        file(GLOB METAL_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/shaders/metal/*.metal
                                                  ${CMAKE_SOURCE_DIR}/shaders/metal/voxrtgi/*.metal)
        set(METAL_LIBS)
        foreach(src ${METAL_SOURCES})
            get_filename_component(name ${src} NAME_WE)
            get_filename_component(dir ${src} DIRECTORY)
            set(headers)
            if(dir MATCHES "voxrtgi$")
                set(headers ${dir}/common.h)
            endif()
            set(air ${CMAKE_BINARY_DIR}/metal/${name}.air)
            set(lib ${dir}/${name}.metallib)
            add_custom_command(OUTPUT ${lib}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/metal
                    # Debug: keep the source in the lib so Xcode's GPU capture can show it.
                    COMMAND xcrun -sdk macosx metal $<$<CONFIG:Debug>:-gline-tables-only$<SEMICOLON>-frecord-sources>
                            -c ${src} -o ${air}
                    COMMAND xcrun -sdk macosx metallib ${air} -o ${lib}
                    DEPENDS ${src} ${headers}
                    COMMENT "metal ${name}"
                    VERBATIM COMMAND_EXPAND_LISTS)
            list(APPEND METAL_LIBS ${lib})
        endforeach()
        add_custom_target(metal_shaders DEPENDS ${METAL_LIBS})
        add_dependencies(itmo_cg metal_shaders)
    endif()
else()
    message(FATAL_ERROR "No support")
endif()

# ---- Math ----
# The engine's math is DirectXMath + DirectXTK SimpleMath (see game/math.hpp).
# Windows: both come with the vcpkg `directxtk` package (also used for WICTextureLoader
# in the D3D11 backend). macOS: DirectXMath from the vcpkg `directxmath` port (portable,
# NEON on arm64) and SimpleMath vendored in external/directxtk-simplemath (no DirectXTK port).
if(WIN32)
    find_package(directxtk CONFIG REQUIRED)
    target_link_libraries(itmo_cg Microsoft::DirectXTK)
else()
    find_package(directxmath CONFIG REQUIRED)
    target_link_libraries(itmo_cg Microsoft::DirectXMath)
    target_sources(itmo_cg PRIVATE external/directxtk-simplemath/SimpleMath.cpp)
    target_include_directories(itmo_cg PRIVATE external/directxtk-simplemath)
endif()

# Assimp (model loading) comes from vcpkg on every platform.
find_package(assimp CONFIG REQUIRED)
target_link_libraries(itmo_cg assimp::assimp)
