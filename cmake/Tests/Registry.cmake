set(CUBATARIUM_CTEST_UNIT_TARGETS
  completed_job_queue_test
  view_ray_math_test
  environment_config_celestial_test
  weather_front_field_test
  fluid_chunk_io_test
  worldgen_biome_features_test
  fluid_worldgen_seal_test
  worldgen_aquifer_test
  job_admission_lifetime_test
  chunk_input_stamp_test
  inputs_still_valid_visual_test
  visible_black_attribution_test
  nearest_visible_slice_test
  draw_oracle_gate_test
  block_catalog_queries_test
  mesh_inputs_catalog_test
  normal_shutdown_test
  frame_deadline_test
  streamer_deadline_policy_test
  streamer_amortize_policy_test
  sticky_overlay_remesh_policy_test
  greedy_vertex_pool_production_test
  column_flow_scheduler_test
  frustum_clip_test
  column_scheduler_audit_repro
  streaming_render_ready_invariants_test
  miss_first_mesh_class_test
  mesh_publish_contract_test
  dense_sky_rows_test
  environment_registry_test
  mesh_gpu_store_mdi_test
  greedy_vertex_pool_lifetime_test
  capture_token_validation_test
  cruise_sot_phase_test
  decor_mesh_integration_test
  relight_result_install_test
  required_data_coverage_test
  chunk_streamer_committed_column_test
  mesh_neighbor_policy_test
  mesh_light_stale_policy_test
  column_emerge_bump_test
  frame_streaming_budget_test
  idle_recovery_policy_test
  chunk_render_demand_test
  packed_quad_parity_test
  seam_absent_neighbor_test
  fog_range_smoother_test
  cave_fog_test
  gpu_extract_mesher_parity_test
)
foreach(_t IN LISTS CUBATARIUM_CTEST_UNIT_TARGETS)
  if(TARGET ${_t})
    add_test(NAME ${_t} COMMAND $<TARGET_FILE:${_t}>)
    set_tests_properties(${_t} PROPERTIES LABELS "unit;streaming")
  endif()
endforeach()

# Auto-register every remaining *_test executable so a single `ctest` runs the
# whole unit suite (tests above keep their unit;streaming labels; explicitly
# registered GPU/audit tests keep theirs). CI's `ctest -L streaming` selection
# is unaffected: these carry the plain "unit" label only.
get_property(CUBATARIUM_REGISTERED_TESTS DIRECTORY PROPERTY TESTS)
get_property(CUBATARIUM_ALL_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_t IN LISTS CUBATARIUM_ALL_TARGETS)
  if(NOT _t MATCHES "_test$")
    continue()
  endif()
  if(_t IN_LIST CUBATARIUM_REGISTERED_TESTS)
    continue()
  endif()
  # Registered separately as a --driver invocation with its own GPU gating.
  if(_t STREQUAL "greedy_vertex_pool_production_test")
    continue()
  endif()
  add_test(NAME ${_t} COMMAND $<TARGET_FILE:${_t}>
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(${_t} PROPERTIES LABELS "unit" TIMEOUT 300)
endforeach()

# Keep the lightweight test source sets linkable as the production chunk
# sources acquire registry lookups and diagnostics. Compile these support
# implementations once instead of copying test-only stubs into each target.
add_library(physics_block_registry_test_support STATIC
  src/Blocks/BlockRegistry.cpp
  src/World/Physics/MaterialReactionRulesRegistry.cpp)
target_include_directories(physics_block_registry_test_support PRIVATE
  ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(physics_block_registry_test_support PRIVATE
  ${PHYSICS_LIGHT_REGISTRY_DEF})
target_link_libraries(physics_block_registry_test_support PUBLIC glm::glm)
if(CUBATARIUM_MSVC_DESKTOP)
  set_property(TARGET physics_block_registry_test_support PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(platform_log_test_support OBJECT
  src/Core/Platform/Log.cpp)
target_include_directories(platform_log_test_support PRIVATE
  ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(platform_log_test_support PUBLIC glog::glog)
if(WIN32)
  target_link_libraries(platform_log_test_support PUBLIC dbghelp)
endif()

get_property(_cutum_directory_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_test_target IN LISTS _cutum_directory_targets)
  if(_test_target STREQUAL PROJECT_NAME
      OR _test_target MATCHES "^CubatariumObjects_"
      OR _test_target STREQUAL "CubatariumQa"
      OR _test_target STREQUAL "CubatariumCompileConfig"
      OR _test_target STREQUAL "cubatarium_version"
      OR _test_target STREQUAL "cubatarium_test_log_stub"
      OR _test_target STREQUAL "physics_block_registry_test_support"
      OR _test_target STREQUAL "platform_log_test_support"
      OR _test_target IN_LIST CUBATARIUM_STATIC_LIBS)
    continue()
  endif()
  get_target_property(_target_type ${_test_target} TYPE)
  if(NOT _target_type STREQUAL "EXECUTABLE")
    continue()
  endif()
  get_target_property(_test_sources ${_test_target} SOURCES)
  if(NOT _test_sources)
    continue()
  endif()

  set(_has_chunk_buffer FALSE)
  set(_has_block_registry FALSE)
  set(_has_chunk_mesh_snapshot FALSE)
  set(_has_chunk_lighting FALSE)
  set(_has_chunk_lighting_stubs FALSE)
  set(_has_world_collision FALSE)
  set(_has_world_collision_creature_stubs FALSE)
  set(_has_platform_log FALSE)
  set(_has_worker_job_kind FALSE)
  set(_has_test_log_stub FALSE)
  set(_has_job_stage_trace_stub FALSE)
  foreach(_source IN LISTS _test_sources)
    get_filename_component(_source_name "${_source}" NAME)
    if(_source_name STREQUAL "ChunkBuffer.cpp")
      set(_has_chunk_buffer TRUE)
    elseif(_source_name STREQUAL "BlockRegistry.cpp")
      set(_has_block_registry TRUE)
    elseif(_source_name STREQUAL "ChunkMeshSnapshot.cpp")
      set(_has_chunk_mesh_snapshot TRUE)
    elseif(_source_name STREQUAL "ChunkLighting.cpp")
      set(_has_chunk_lighting TRUE)
    elseif(_source_name STREQUAL "ChunkLightingTestStubs.cpp")
      set(_has_chunk_lighting_stubs TRUE)
    elseif(_source_name STREQUAL "WorldCollision.cpp")
      set(_has_world_collision TRUE)
    elseif(_source_name STREQUAL "WorldCollisionCreatureStubs.cpp")
      set(_has_world_collision_creature_stubs TRUE)
    elseif(_source_name STREQUAL "Log.cpp")
      set(_has_platform_log TRUE)
    elseif(_source_name STREQUAL "TestLogStub.cpp")
      set(_has_test_log_stub TRUE)
    elseif(_source_name STREQUAL "WorkerJobKind.cpp")
      set(_has_worker_job_kind TRUE)
    endif()
    if(_source_name MATCHES "Test\\.cpp$")
      if(IS_ABSOLUTE "${_source}")
        set(_source_path "${_source}")
      else()
        set(_source_path "${CMAKE_SOURCE_DIR}/${_source}")
      endif()
      if(EXISTS "${_source_path}")
        file(STRINGS "${_source_path}" _logger_stub_lines
          REGEX "void[ \t]+CubatariumLogInfo\\(")
        if(_logger_stub_lines)
          set(_has_test_log_stub TRUE)
        endif()
        file(STRINGS "${_source_path}" _job_stage_trace_stub_lines
          REGEX "UJobStageTrace::GetStreamingFrameEpoch\\(")
        if(_job_stage_trace_stub_lines)
          set(_has_job_stage_trace_stub TRUE)
        endif()
      endif()
    endif()
  endforeach()

  get_target_property(_test_link_libs ${_test_target} LINK_LIBRARIES)
  set(_links_world_data FALSE)
  set(_links_full_engine FALSE)
  if(_test_link_libs)
    if("cubatarium_test_log_stub" IN_LIST _test_link_libs)
      set(_has_test_log_stub TRUE)
    endif()
    if("cubatarium_world_data" IN_LIST _test_link_libs)
      set(_links_world_data TRUE)
      set(_has_worker_job_kind TRUE)
    endif()
    if("cubatarium_core" IN_LIST _test_link_libs
        OR "cubatarium_content" IN_LIST _test_link_libs
        OR "cubatarium_audio" IN_LIST _test_link_libs)
      set(_has_worker_job_kind TRUE)
    endif()
    if("CubatariumCompileConfig" IN_LIST _test_link_libs)
      set(_links_full_engine TRUE)
    endif()
  endif()
  if((_has_chunk_buffer OR _links_world_data)
      AND NOT _has_block_registry AND NOT _links_full_engine)
    set_property(TARGET ${_test_target} APPEND PROPERTY LINK_LIBRARIES
      physics_block_registry_test_support)
  endif()
  if(_has_world_collision AND NOT _has_world_collision_creature_stubs)
    target_sources(${_test_target} PRIVATE
      src/Test/WorldCollisionCreatureStubs.cpp)
  endif()
  if(_has_chunk_lighting AND NOT _has_chunk_lighting_stubs
      AND NOT _has_job_stage_trace_stub)
    target_sources(${_test_target} PRIVATE
      src/Test/ChunkLightingTestStubs.cpp)
  endif()
  set(_needs_platform_log FALSE)
  if(_has_chunk_mesh_snapshot AND NOT _has_platform_log
      AND NOT _has_test_log_stub)
    target_sources(${_test_target} PRIVATE
      $<TARGET_OBJECTS:platform_log_test_support>)
    set_property(TARGET ${_test_target} APPEND PROPERTY LINK_LIBRARIES
      glog::glog)
    if(WIN32)
      set_property(TARGET ${_test_target} APPEND PROPERTY LINK_LIBRARIES
        dbghelp)
    endif()
    set(_needs_platform_log TRUE)
  elseif(_has_platform_log)
    set(_needs_platform_log TRUE)
  endif()
  if(_needs_platform_log
      AND NOT _has_worker_job_kind)
    set_property(TARGET ${_test_target} APPEND PROPERTY LINK_LIBRARIES
      cubatarium_core)
  endif()
endforeach()

cubatarium_add_test(NAME human_motion_camera_test
    SOURCES src/Test/HumanMotionCameraTest.cpp
            src/Items/ItemRenderAsset.cpp
            src/Items/ItemVisualState.cpp
            src/Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.cpp
            src/Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonLoader.cpp
            src/Creatures/Visual/BoneSkeleton/BoneSkeletonHierarchy.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME human_motion_camera_test COMMAND $<TARGET_FILE:human_motion_camera_test>
    "${CMAKE_SOURCE_DIR}/models/creatures/human/appearance/male_short.geo.json")
set_tests_properties(human_motion_camera_test PROPERTIES LABELS "unit;player;camera;items")

# Slot/economy regressions are required in Release CI, not merely built.
foreach(_item_test inventory_transactions_test armor_equipment_test resource_economy_test
        recipe_registry_test inventory_mode_test item_survival_hooks_test)
    if(NOT TEST ${_item_test})
        add_test(NAME ${_item_test} COMMAND $<TARGET_FILE:${_item_test}>)
    endif()
    set_tests_properties(${_item_test} PROPERTIES LABELS "unit;items")
endforeach()

if(NOT ANDROID AND TARGET glfw AND TARGET GLEW::GLEW)
  cubatarium_add_test(NAME texture_publication_driver_test
    SOURCES
      src/Render/Textures/TextureBase.cpp
      src/Render/Textures/TextureCube.cpp
      src/World/Physics/MaterialReactionRulesRegistry.cpp
      src/Core/Memory/StbiImageCodec.cpp
      src/Test/TexturePublicationDriverTest.cpp
    DEFINITIONS CUBA_TEXTURE_PUBLICATION_TEST=1
    LIBRARIES cubatarium_content glm::glm nlohmann_json::nlohmann_json GLEW::GLEW OpenGL::GL glfw)
  if(WIN32)
    target_compile_definitions(texture_publication_driver_test PRIVATE GLEW_STATIC)
  endif()
  add_test(NAME texture_publication_driver_test COMMAND $<TARGET_FILE:texture_publication_driver_test>)
  if(MSVC)
    add_test(NAME texture_publication_mixed_window_test
        COMMAND $<TARGET_FILE:texture_publication_driver_test> --mixed-window
            ${CMAKE_CURRENT_BINARY_DIR}/texture-publication-mixed-window.json
        CONFIGURATIONS Release)
    set_tests_properties(texture_publication_mixed_window_test PROPERTIES
        LABELS "gpu;integration;texture;memory" SKIP_RETURN_CODE 77 TIMEOUT 120)
  endif()
  add_test(NAME catalog_gpu_texture_owner_binding_test COMMAND $<TARGET_FILE:texture_publication_driver_test>
      ${CMAKE_CURRENT_BINARY_DIR}/catalog-gpu-texture-owner-binding.json)
  set_tests_properties(catalog_gpu_texture_owner_binding_test PROPERTIES LABELS "gpu;integration;catalog" SKIP_RETURN_CODE 77 TIMEOUT 120)
  set_tests_properties(texture_publication_driver_test PROPERTIES LABELS "gpu;integration;texture;memory" SKIP_RETURN_CODE 77 TIMEOUT 120)
endif()
