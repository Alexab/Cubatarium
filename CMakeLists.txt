cmake_minimum_required(VERSION 3.15)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

# Static vcpkg triplet on Windows hosts. /MT runtime is applied after project()
# only for MSVC / clang-cl Р вЂћLL GNU-style Clang (linux-ninja preset) must not get /Zc flags.
if(WIN32)
    set(VCPKG_TARGET_TRIPLET "x64-windows-static" CACHE STRING "vcpkg triplet" FORCE)
    set(VCPKG_APPLOCAL_DEPS OFF CACHE BOOL "Copy DLL deps next to exe" FORCE)
    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "vcpkg manifest mode" FORCE)
endif()

project(Cubatarium VERSION 0.0.5 LANGUAGES CXX)

enable_testing()

# Helper for the hand-maintained unit-test executables: one call replaces the
# add_executable + include/definitions/libraries boilerplate each test used to
# repeat. Sources stay per-test on purpose (tests link minimal source subsets
# with stubs instead of a monolithic library).
function(cubatarium_add_test)
    cmake_parse_arguments(CAT "" "NAME"
        "SOURCES;DEFINITIONS;LIBRARIES;WIN32_LIBRARIES" ${ARGN})
    if(NOT CAT_NAME)
        message(FATAL_ERROR "cubatarium_add_test requires NAME")
    endif()
    add_executable(${CAT_NAME} ${CAT_SOURCES})
    if("src/Creatures/Core/CreatureInventory.cpp" IN_LIST CAT_SOURCES)
        target_sources(${CAT_NAME} PRIVATE
            src/Audio/AudioApi.cpp src/Audio/AudioEventQueue.cpp)
    endif()
    target_include_directories(${CAT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(CAT_DEFINITIONS)
        target_compile_definitions(${CAT_NAME} PRIVATE ${CAT_DEFINITIONS})
    endif()
    if(CAT_LIBRARIES)
        target_link_libraries(${CAT_NAME} ${CAT_LIBRARIES})
    endif()
    if(CAT_WIN32_LIBRARIES AND WIN32)
        target_link_libraries(${CAT_NAME} ${CAT_WIN32_LIBRARIES})
    endif()
endfunction()



# MSVC desktop static CRT (/MT). Skip for GNU-style Clang on Windows (e.g. linux-ninja preset).
set(CUBATARIUM_MSVC_DESKTOP FALSE)
if(WIN32)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        set(CUBATARIUM_MSVC_DESKTOP TRUE)
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
           AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        set(CUBATARIUM_MSVC_DESKTOP TRUE)
    endif()
endif()
if(CUBATARIUM_MSVC_DESKTOP)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        CACHE STRING "MSVC runtime library (/MT)" FORCE)
    include(${CMAKE_SOURCE_DIR}/cmake/AssertWindowsStatic.cmake)
elseif(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
       AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    # clang++ on Windows with x64-windows-static vcpkg deps must use /MT too.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        CACHE STRING "MSVC runtime library (/MT for static vcpkg)" FORCE)
endif()

option(CUBATARIUM_ENABLE_TSAN "Build with ThreadSanitizer (Linux Clang/GCC)" OFF)
if(CUBATARIUM_ENABLE_TSAN)
    if((CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU") AND NOT WIN32)
        add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
        add_link_options(-fsanitize=thread)
    else()
        message(WARNING "CUBATARIUM_ENABLE_TSAN is only supported on Linux with Clang/GCC")
    endif()
endif()

option(CUBATARIUM_RELEASE_SYMBOLS "Generate profiling symbols for the optimized Windows desktop executable" OFF)
option(CUBATARIUM_ENABLE_NATIVE_QA "Build native QA probes and test hooks into Cubatarium" ON)
option(CUBATARIUM_ENABLE_TRACY "Embed Tracy profiler client (zones + FrameMark)" OFF)
if(CUBATARIUM_ENABLE_TRACY)
    include(FetchContent)
    set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND ON CACHE BOOL "" FORCE)
    set(TRACY_CALLSTACK ON CACHE BOOL "" FORCE)
    # Avoid Tracy GUI / capture tools in the game target; client only.
    set(TRACY_STATIC ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG v0.11.1
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(tracy)
    message(STATUS "CUBATARIUM_ENABLE_TRACY=ON — TracyClient linked into Cubatarium")
endif()

# Version.h: generated at configure time (so it always exists) and refreshed on
# every build by the cubatarium_version target (see cmake/GenerateVersionHeader.cmake).
set(CUBATARIUM_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${CUBATARIUM_GENERATED_DIR}")
set(CUBATARIUM_CRT_FILE_TABLE_PROFILE 0)
if(CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION STREQUAL "10.0.26100.0")
    set(CUBATARIUM_CRT_FILE_TABLE_PROFILE 1)
endif()
file(GENERATE OUTPUT "${CUBATARIUM_GENERATED_DIR}/WindowsCrtFileTableProfile.h"
    CONTENT "#pragma once\n#define CUBATARIUM_CRT_FILE_TABLE_PROFILE ${CUBATARIUM_CRT_FILE_TABLE_PROFILE}\n")
set(_cubatarium_version_args
    -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DTEMPLATE=${CMAKE_SOURCE_DIR}/src/Version.h.in
    -DOUTPUT=${CUBATARIUM_GENERATED_DIR}/Version.h
    -DFALLBACK_VERSION=${PROJECT_VERSION}
)
execute_process(COMMAND ${CMAKE_COMMAND} ${_cubatarium_version_args}
    -P ${CMAKE_SOURCE_DIR}/cmake/GenerateVersionHeader.cmake)
# MSBuild drops empty environment entries. An empty indexed Git option
# is meaningful, and a missing value causes even rev-parse to fail. Remember
# only the empty indices seen at configure time, never keys or values.
set(_version_command "${CMAKE_COMMAND}")
if(CMAKE_GENERATOR MATCHES "^Visual Studio" AND "$ENV{GIT_CONFIG_COUNT}" MATCHES "^[1-9][0-9]*$")
    set(_empty_git_indices)
    math(EXPR _last_git_index "$ENV{GIT_CONFIG_COUNT} - 1")
    foreach(_i RANGE ${_last_git_index})
        if(DEFINED ENV{GIT_CONFIG_VALUE_${_i}} AND "$ENV{GIT_CONFIG_VALUE_${_i}}" STREQUAL "")
            list(APPEND _empty_git_indices ${_i})
        endif()
    endforeach()
    if(NOT "${_empty_git_indices}" STREQUAL "")
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            list(JOIN _empty_git_indices "," _empty_git_list)
            set(_version_command "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/cmake/RunVersionWithGitEnv.py"
                "${_empty_git_list}" "${CMAKE_COMMAND}")
        else()
            message(WARNING "MSBuild may drop empty Git options and cause a fallback version")
        endif()
    endif()
endif()
add_custom_target(cubatarium_version ALL
    COMMAND ${_version_command} ${_cubatarium_version_args}
        -P ${CMAKE_SOURCE_DIR}/cmake/GenerateVersionHeader.cmake
    BYPRODUCTS ${CUBATARIUM_GENERATED_DIR}/Version.h
    COMMENT "Refreshing Cubatarium version from git"
    VERBATIM
)

set(CMAKE_CXX_STANDARD 17)

# Multi-config generators select the active configuration at build time.
if(MSVC)
    add_compile_options("$<$<CONFIG:Debug>:/Zi;/Od>")
else()
    add_compile_options("$<$<CONFIG:Debug>:-g;-O0>")
endif()

if(NOT ANDROID)
    find_package(PkgConfig REQUIRED)
    find_package(OpenGL REQUIRED)

    if(WIN32)
        find_package(glfw3 REQUIRED)
    else()
        find_package(glfw3 REQUIRED)
    endif()

    find_package(glm REQUIRED)
    find_package(GLEW REQUIRED)
    find_package(Freetype REQUIRED)
    find_package(nlohmann_json REQUIRED)
    include(cmake/CubatariumJsonLexer.cmake)
    if(CUBATARIUM_MSVC_DESKTOP)
        include(cmake/CubatariumGlog.cmake)
    else()
        find_package(glog CONFIG REQUIRED)
    endif()
    # vcpkg glog exports /Zc:__cplusplus for MSVC ABI; clang++ (GNU driver) rejects it.
    if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
       AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
        set_target_properties(glog::glog PROPERTIES INTERFACE_COMPILE_OPTIONS "")
    endif()
endif()

# Vendored stb headers (stb_image v2.30, stb_image_write v1.16) are tracked in
# git. Do not silently download unpinned code from master at configure time;
# fail loudly instead so builds stay reproducible.
set(STB_IMAGE_HEADER "${CMAKE_SOURCE_DIR}/src/ThirdParty/stb_image.h")
set(STB_IMAGE_WRITE_HEADER "${CMAKE_SOURCE_DIR}/src/ThirdParty/stb_image_write.h")
foreach(_stb_header IN ITEMS "${STB_IMAGE_HEADER}" "${STB_IMAGE_WRITE_HEADER}")
    if(NOT EXISTS "${_stb_header}")
        message(FATAL_ERROR
            "Vendored stb header missing: ${_stb_header}\n"
            "stb headers are tracked in git (src/ThirdParty/). "
            "Restore it with: git checkout -- ${_stb_header}")
    endif()
endforeach()

include(cmake/Sources.cmake)

if(WIN32)
    set(CUBATARIUM_WIN_RC "${CMAKE_SOURCE_DIR}/resources/branding/Cubatarium.rc")
endif()

# --- Android native library ---
if(ANDROID)
    include(cmake/Android.cmake)
    return()
endif()

set(CUBATARIUM_RUN_DIR "${CMAKE_SOURCE_DIR}/bin" CACHE PATH "Runtime directory (executable + game data)")
file(MAKE_DIRECTORY "${CUBATARIUM_RUN_DIR}")

set(CUBATARIUM_DESKTOP_SOURCES ${SOURCES} ${HEADERS})
if(WIN32 AND EXISTS "${CUBATARIUM_WIN_RC}")
    list(APPEND CUBATARIUM_DESKTOP_SOURCES "${CUBATARIUM_WIN_RC}")
endif()

# Visual Studio/MSBuild tracks incremental state per project. Keeping hundreds
# of translation units in one project makes an interrupted build discard the
# results of every unfinished compiler batch. Use small OBJECT libraries so
# each subsystem has its own project, object directory and MSBuild tlog files.
# Other generators retain the original single-target build (Ninja already
# schedules and tracks translation units independently).
if(MSVC AND CMAKE_GENERATOR MATCHES "^Visual Studio")
    add_library(CubatariumCompileConfig INTERFACE)
    target_include_directories(CubatariumCompileConfig INTERFACE
        ${CMAKE_SOURCE_DIR}/src
        ${CUBATARIUM_GENERATED_DIR}
    )
    target_link_libraries(CubatariumCompileConfig INTERFACE
        OpenGL::GL
        glfw
        glm::glm
        GLEW::GLEW
        Freetype::Freetype
        nlohmann_json::nlohmann_json
        glog::glog
    )
    target_compile_options(CubatariumCompileConfig INTERFACE /MP)
    target_compile_definitions(CubatariumCompileConfig INTERFACE
        $<$<CONFIG:Debug>:CUBATARIUM_DEBUG>
    )
    if(CUBATARIUM_MSVC_DESKTOP)
        target_compile_definitions(CubatariumCompileConfig INTERFACE CUBATARIUM_GLOG_RESOURCE_SOURCE=1)
    endif()
    if(WIN32)
        target_compile_definitions(CubatariumCompileConfig INTERFACE WIN32 GLEW_STATIC)
        target_link_libraries(CubatariumCompileConfig INTERFACE ole32 uuid)
    endif()
    if(CUBATARIUM_ENABLE_TRACY)
        target_link_libraries(CubatariumCompileConfig INTERFACE TracyClient)
        target_compile_definitions(CubatariumCompileConfig INTERFACE CUBATARIUM_ENABLE_TRACY)
    endif()

    foreach(_source IN LISTS SOURCES)
        # Keep the existing paths used by offline diagnostic readers.
        if(_source STREQUAL "src/App/Platform/StreamingSchedulerReinitProbe.cpp" OR
           _source STREQUAL "src/App/Platform/AsyncIoStorageFixture.cpp" OR
           _source STREQUAL "src/ResourcePacks/ResourcePackSmoke.cpp")
            set(_group "app_qa")
        elseif(_source MATCHES "^src/([^/]+/[^/]+)/")
            set(_group "${CMAKE_MATCH_1}")
        else()
            get_filename_component(_group "${_source}" DIRECTORY)
        endif()
        string(TOLOWER "${_group}" _group)
        string(REGEX REPLACE "[^a-z0-9_]" "_" _group "${_group}")
        list(APPEND CUBATARIUM_OBJECT_SOURCES_${_group} "${_source}")
        list(APPEND CUBATARIUM_OBJECT_GROUPS "${_group}")
    endforeach()
    list(REMOVE_DUPLICATES CUBATARIUM_OBJECT_GROUPS)

    set(CUBATARIUM_DESKTOP_SOURCES ${HEADERS})
    foreach(_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
        if(_group STREQUAL "app_qa")
            set(_object_target CubatariumQa)
        else()
            set(_object_target "CubatariumObjects_${_group}")
        endif()
        add_library(${_object_target} OBJECT ${CUBATARIUM_OBJECT_SOURCES_${_group}})
        if(_group STREQUAL "app_qa")
            # Storage integration tests iterate the object groups by their original names.
            add_library(CubatariumObjects_app_qa ALIAS CubatariumQa)
        endif()
        # The executable's dependency only orders its own sources/link. These
        # object libraries also include Version.h and must see the refreshed
        # header before their compiler dependency scan, including MSBuild's.
        add_dependencies(${_object_target} cubatarium_version)
        target_link_libraries(${_object_target} PRIVATE CubatariumCompileConfig)
        set_property(TARGET ${_object_target} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        list(APPEND CUBATARIUM_DESKTOP_SOURCES $<TARGET_OBJECTS:${_object_target}>)
    endforeach()
    if(WIN32 AND EXISTS "${CUBATARIUM_WIN_RC}")
        list(APPEND CUBATARIUM_DESKTOP_SOURCES "${CUBATARIUM_WIN_RC}")
    endif()
endif()

add_executable(${PROJECT_NAME} ${CUBATARIUM_DESKTOP_SOURCES})
add_dependencies(${PROJECT_NAME} cubatarium_version)
if(CUBATARIUM_MSVC_DESKTOP AND CUBATARIUM_RELEASE_SYMBOLS)
    # Visual Studio compiles the game in object libraries. Other generators
    # compile the same sources directly on the executable.
    if(TARGET CubatariumCompileConfig)
        target_compile_options(CubatariumCompileConfig INTERFACE $<$<CONFIG:Release>:/Zi>)
    endif()
    target_compile_options(${PROJECT_NAME} PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(${PROJECT_NAME} PRIVATE
        $<$<CONFIG:Release>:/DEBUG:FULL>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/INCREMENTAL:NO>)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        PDB_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/symbols/Release")
endif()
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /MP)
endif()

add_library(cubatarium_test_log_stub STATIC
    src/Test/Support/TestLogStub.cpp)
target_include_directories(cubatarium_test_log_stub PRIVATE ${CMAKE_SOURCE_DIR}/src)

include(cmake/Tests/App.cmake)
include(cmake/Tests/TerrainStorage.cmake)
include(cmake/Tests/Creatures.cmake)
include(cmake/Tests/Physics.cmake)
include(cmake/Tests/Gameplay.cmake)
include(cmake/Tests/Lighting.cmake)
include(cmake/Tests/Streaming.cmake)
include(cmake/Tests/Render.cmake)
include(cmake/Tests/DecorMesh.cmake)
include(cmake/Tests/Worldgen.cmake)
include(cmake/Tests/Fluid.cmake)
include(cmake/Tests/GenerationStorage.cmake)
include(cmake/Tests/Integration.cmake)

if(WIN32)
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(CUBATARIUM_MSVC_DESKTOP
   OR (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
       AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU"))
    set_property(TARGET ${PROJECT_NAME} PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CUBATARIUM_GENERATED_DIR}
)

if(CUBATARIUM_MSVC_DESKTOP)
    target_compile_definitions(${PROJECT_NAME} PRIVATE CUBATARIUM_GLOG_RESOURCE_SOURCE=1)
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE
    OpenGL::GL
    glfw
    glm::glm
    GLEW::GLEW
    Freetype::Freetype
    nlohmann_json::nlohmann_json
    glog::glog
)

if(CUBATARIUM_ENABLE_TRACY)
    target_link_libraries(${PROJECT_NAME} PRIVATE TracyClient)
    target_compile_definitions(${PROJECT_NAME} PRIVATE CUBATARIUM_ENABLE_TRACY)
endif()

if(WIN32)
    target_compile_definitions(${PROJECT_NAME} PRIVATE "WIN32" GLEW_STATIC)
    target_link_libraries(${PROJECT_NAME} PRIVATE dbghelp ole32 uuid)
endif()

if(UNIX AND NOT ANDROID)
    target_link_options(${PROJECT_NAME} PRIVATE -rdynamic)
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE
    $<$<CONFIG:Debug>:CUBATARIUM_DEBUG>
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    # Release (and ship configs) → bin/ for flight-sim + IDE Run.
    # Debug → build tree so Debug/Release never fight over bin/Cubatarium.exe.
    RUNTIME_OUTPUT_DIRECTORY ${CUBATARIUM_RUN_DIR}
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CUBATARIUM_RUN_DIR}
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CUBATARIUM_RUN_DIR}
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CUBATARIUM_RUN_DIR}
)

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        -DSYNC_SRC="${CMAKE_SOURCE_DIR}/shaders"
        -DSYNC_DST="${CUBATARIUM_RUN_DIR}/shaders"
        -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
    COMMENT "Syncing shaders to runtime directory"
)

# Seed bin/config.json from template only on first run (never overwrite runtime config).
if(EXISTS "${CMAKE_SOURCE_DIR}/config.json.example")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DCONFIG_SRC="${CMAKE_SOURCE_DIR}/config.json.example"
            -DCONFIG_DST="${CUBATARIUM_RUN_DIR}/config.json"
            -P "${CMAKE_SOURCE_DIR}/cmake/copy_config_if_missing.cmake"
        COMMENT "Seeding config.json next to executable if missing"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/prefabs")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/prefabs"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/prefabs"
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Syncing prefabs to runtime directory"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/models")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/models"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/models"
            -DSYNC_MIRROR=ON
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Syncing models to runtime directory (mirror prune)"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/textures")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/textures"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/textures"
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Syncing textures to runtime directory"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/objects")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/objects"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/objects"
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Syncing objects to runtime directory"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/content")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/content"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/content"
            -DSYNC_MIRROR=ON
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Syncing content data to runtime directory (mirror prune)"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/resource_packs")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/resource_packs"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/resource_packs"
            -DSYNC_EXCLUDE_PREFIX="_build_staging_"
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Syncing resource packs to runtime directory"
    )
endif()

# Cubatarium AssetGen may remove generated blocks and textures after a catalog
# change. Mirror only its owned pack so deleted assets cannot remain in bin and
# create conflicting block IDs in previously saved worlds; user-installed packs
# beside it stay untouched.
if(EXISTS "${CMAKE_SOURCE_DIR}/resource_packs/cubatarium_worldgen_cc0")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/resource_packs/cubatarium_worldgen_cc0"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/resource_packs/cubatarium_worldgen_cc0"
            -DSYNC_MIRROR=ON
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Pruning removed generated assets from Cubatarium Worldgen runtime pack"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/fonts")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSYNC_SRC="${CMAKE_SOURCE_DIR}/fonts"
            -DSYNC_DST="${CUBATARIUM_RUN_DIR}/fonts"
            -P "${CMAKE_SOURCE_DIR}/cmake/sync_runtime_subdir.cmake"
        COMMENT "Syncing fonts to runtime directory"
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/resources/branding/icon-64.png")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/resources/branding/icon-64.png"
            "${CUBATARIUM_RUN_DIR}/icon.png"
        COMMENT "Copying window icon to runtime directory"
    )
endif()

if(WIN32)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND PowerShell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/scripts/build/verify-windows-exe.ps1"
            -ExePath "$<TARGET_FILE:${PROJECT_NAME}>"
        COMMENT "Verifying static Windows executable (no vcpkg/VC++ DLL deps)"
        VERBATIM
    )
endif()

include(cmake/Tests/Policies.cmake)
include(cmake/Tests/Registry.cmake)

# Stage 0 visual-stability gate (docs: AGENTS.md). Tests that protect the
# light-certificate / mesh-publication / light-binding / underwater-fog
# invariants behind the stable world visuals. Run them with
#   python -B tools/run_visual_gate.py   (fails if a GPU test is skipped)
set(CUBATARIUM_VISUAL_GATE_TESTS
    light_calculation_certificate_test light_cache_certificate_test
    relight_result_install_test air_relight_install_test relight_install_planner_test
    relight_retry_pressure_test relight_retry_retirement_test
    column_light_reconciliation_test
    async_relight_lifecycle_test async_relight_capture_domain_test
    async_relight_overflow_refusal_test async_relight_resize_test
    published_light_cancel_refusal_test published_light_notification_test
    published_light_refusal_test
    streaming_render_ready_invariants_test mesh_publish_contract_test
    mesh_light_stale_policy_test mesh_reconcile_snapshot_test
    seam_absent_neighbor_test terrain_mesh_dirty_seam_test dig_seam_queue_test
    decor_mesh_integration_test packed_quad_parity_test
    gpu_extract_mesher_parity_test gpu_greedy_face_extract_test
    underwater_fog_column_test underwater_waterline_test fluid_surface_map_logic_test
    section_render_light_bindings_driver_test gpu_geometry_light_lifecycle_driver_test
    gpu_packed_first_reject_driver_test gpu_packed_stale_dark_reject_driver_test
    gpu_packed_expired_lit_reject_driver_test gpu_packed_live_lit_reject_driver_test
    gpu_relight_snapshot_driver_test gpu_relight_snapshot_gl33_driver_test
    section_light_atlas_driver_test section_light_atlas_gles_driver_test
    bound_section_light_probe_driver_test cross_light_bindings_gles_driver_test
    greedy_vertex_pool_driver_test
    chunk_lighting_propagation_test
    light_sync-noop_test light_sync-neighbor_test light_sync-halo_test
    light_unknown-boundary_test light_sparse-sky_test light_sync-parity_test
    light_edit-contract_test light_edit-memory_test light_six-faces_test
    gpu_light_transport_driver_test gpu_skylight_column_seed_test
    gpu_skylight_merge_test gpu_skylight_seed_fluid_test
    section_light_job_order_test section_skylight_frontier_test
    section_light_field_ownership_test
    fluid_surface_slice_test fluid_surface_pack_reuse_test fluid_mesh_faces_test
    gpu_material_visibility_driver_test gpu_packed_publication_notice_driver_test
    gpu_packed_boundary_notice_driver_test gpu_packed_parked_repair_driver_test
    mesh_publication_notice_test mesh_boundary_repair_notice_test)
set(_cubatarium_visual_missing)
foreach(_cubatarium_visual_test IN LISTS CUBATARIUM_VISUAL_GATE_TESTS)
  if(TEST ${_cubatarium_visual_test})
    set_property(TEST ${_cubatarium_visual_test} APPEND PROPERTY LABELS visual)
  else()
    list(APPEND _cubatarium_visual_missing ${_cubatarium_visual_test})
  endif()
endforeach()
# A listed test that is not registered silently weakens the gate: refuse it on
# the desktop toolchain (other toolchains register a subset and only warn).
if(_cubatarium_visual_missing)
  if(CUBATARIUM_MSVC_DESKTOP)
    message(FATAL_ERROR "Visual gate tests not registered: ${_cubatarium_visual_missing}")
  else()
    message(WARNING "Visual gate tests not registered on this toolchain: ${_cubatarium_visual_missing}")
  endif()
endif()
# tools/run_visual_gate.py compares this list with `ctest -N -L visual` so a
# later set_tests_properties(... LABELS ...) that drops the label is caught.
file(WRITE ${CMAKE_BINARY_DIR}/visual_gate_tests.txt "${CUBATARIUM_VISUAL_GATE_TESTS}")