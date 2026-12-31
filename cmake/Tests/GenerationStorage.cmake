if(CUBATARIUM_MSVC_DESKTOP)
cubatarium_add_test(NAME pipeline_retained_storage_test
    SOURCES ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES} src/Test/PipelineRetainedStorageTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog
    WIN32_LIBRARIES dbghelp)
add_test(NAME pipeline_retained_storage_test COMMAND $<TARGET_FILE:pipeline_retained_storage_test>
    ${CMAKE_CURRENT_BINARY_DIR}/pipeline-retained-storage.json)
set_tests_properties(pipeline_retained_storage_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
cubatarium_add_test(NAME runtime_name_storage_test
    SOURCES ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES}
        src/ResourcePacks/BlockMergeRegistry.cpp
        src/ResourcePacks/BlockCatalogMerger.cpp
        src/ResourcePacks/RuntimeBlockOverlay.cpp
        src/ResourcePacks/PlaceholderTextureCache.cpp
        src/Test/RuntimeNameStorageTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog
    WIN32_LIBRARIES dbghelp)
add_test(NAME runtime_name_storage_test COMMAND $<TARGET_FILE:runtime_name_storage_test>
    ${CMAKE_CURRENT_BINARY_DIR}/runtime-name-storage.json)
set_tests_properties(runtime_name_storage_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
if(CUBATARIUM_MSVC_DESKTOP)
  cubatarium_add_test(NAME frame_watchdog_exit_test SOURCES src/Test/FrameWatchdogExitTest.cpp)
  foreach(_interval IN ITEMS 0 10 60000)
    set(_watchdog_case frame_watchdog_exit_${_interval})
    if(_interval EQUAL 0)
      set(_watchdog_case frame_watchdog_exit_test)
    endif()
    add_test(NAME ${_watchdog_case}
        COMMAND frame_watchdog_exit_test ${_interval})
    set_tests_properties(${_watchdog_case} PROPERTIES
        ENVIRONMENT "CUBA_REGISTERED_STACK_CHECKPOINTS=1" TIMEOUT 8 LABELS "unit;ownership")
  endforeach()
endif()
cubatarium_add_test(NAME engine_thread_storage_test
    SOURCES src/Test/EngineThreadStorageTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME engine_thread_storage_test COMMAND $<TARGET_FILE:engine_thread_storage_test>
    ${CMAKE_CURRENT_BINARY_DIR}/engine-thread-storage.json)
set_tests_properties(engine_thread_storage_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
if(TARGET CubatariumCompileConfig)
  foreach(_storage_spec IN ITEMS "world_owned_storage_test|WorldOwnedStorageTest|world-owned-storage" "member_callback_storage_test|MemberCallbackStorageTest|member-callback-storage" "root_storage_source_test|RootStorageSourceTest|root-storage-source" "application_operation_storage_test|ApplicationOperationStorageTest|application-operation-storage" "async_io_storage_test|AsyncIoStorageTest|async-io-storage")
    string(REPLACE "|" ";" _storage_fields "${_storage_spec}")
    list(GET _storage_fields 0 _storage_target)
    list(GET _storage_fields 1 _storage_source)
    list(GET _storage_fields 2 _storage_report)
    cubatarium_add_test(NAME ${_storage_target}
      SOURCES src/Test/${_storage_source}.cpp
      LIBRARIES CubatariumCompileConfig ${CUBATARIUM_STATIC_LIBS}
      WIN32_LIBRARIES dbghelp)
  foreach(_world_source_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
    if(_world_source_group STREQUAL "src")
      if(NOT CUBATARIUM_OBJECT_SOURCES_src STREQUAL "src/main.cpp")
        message(FATAL_ERROR "world_owned_storage_test requires explicit handling of new root sources")
      endif()
    else()
      target_sources(${_storage_target} PRIVATE $<TARGET_OBJECTS:CubatariumObjects_${_world_source_group}>)
    endif()
  endforeach()
    add_test(NAME ${_storage_target} COMMAND $<TARGET_FILE:${_storage_target}>
      ${CMAKE_CURRENT_BINARY_DIR}/${_storage_report}.json)
    set_tests_properties(${_storage_target} PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
  endforeach()
  if(NOT CUBATARIUM_ENABLE_NATIVE_QA)
    target_sources(async_io_storage_test PRIVATE src/App/Platform/AsyncIoStorageFixture.cpp)
  endif()
  if(MSVC)
    # The source/ownership fixture instantiates enough test-only templates to
    # exceed the standard COFF section count;engine compile options stay shared.
    target_compile_options(world_owned_storage_test PRIVATE "$<$<CONFIG:Release>:/bigobj>")
  endif()
  add_test(NAME visual_admission_height_ranges_test
    COMMAND $<TARGET_FILE:world_owned_storage_test> --visual-admission-height-ranges)
  set_tests_properties(visual_admission_height_ranges_test PROPERTIES
    LABELS "integration;streaming;regression" TIMEOUT 120)
  set_tests_properties(application_operation_storage_test PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  cubatarium_add_test(NAME legacy_fp_item_field_driver_test
    SOURCES src/Test/LegacyFpItemFieldDriverTest.cpp
    LIBRARIES CubatariumCompileConfig ${CUBATARIUM_STATIC_LIBS}
    WIN32_LIBRARIES dbghelp)
  foreach(_legacy_fp_source_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
    if(_legacy_fp_source_group STREQUAL "src")
      if(NOT CUBATARIUM_OBJECT_SOURCES_src STREQUAL "src/main.cpp")
        message(FATAL_ERROR "legacy_fp_item_field_driver_test requires explicit handling of new root sources")
      endif()
    else()
      target_sources(legacy_fp_item_field_driver_test PRIVATE
        $<TARGET_OBJECTS:CubatariumObjects_${_legacy_fp_source_group}>)
    endif()
  endforeach()
  add_test(NAME legacy_fp_item_field_driver_test
    COMMAND $<TARGET_FILE:legacy_fp_item_field_driver_test>
      "${CMAKE_SOURCE_DIR}"
      "${CMAKE_CURRENT_BINARY_DIR}/s5-legacy-loose/driver.json")
  set_tests_properties(legacy_fp_item_field_driver_test PROPERTIES
    LABELS "gpu;integration;rendering;lighting"
    ENVIRONMENT "CUBA_VISUAL_BLACK_TRACE=1;CUBATARIUM_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/s5-legacy-loose/driver-logs"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
  # This stand-alone fixture uses the authored mesh with the sealed 2x2 test
  # texture. Never depend on an untracked absolute path from a previous run.
  set(_dig_source "${CMAKE_SOURCE_DIR}/tests/fixtures/fp-dig-tool")
  set(_dig_root "${CMAKE_CURRENT_BINARY_DIR}/ctest-fixtures/fp-dig-tool")
  function(_stage_dig_input input target expected)
    file(SHA256 "${input}" actual)
    if(NOT actual STREQUAL expected)
      message(FATAL_ERROR "Unexpected dig tool fixture input: ${input}")
    endif()
    configure_file("${input}" "${_dig_root}/${target}" COPYONLY)
  endfunction()
  _stage_dig_input("${_dig_source}/fixture.json" fixture.json
    84c82d53bbfe7025230abcd84d917783c28fc3ffe470392e3b9f386bdf9562b9)
  _stage_dig_input("${_dig_source}/diffuse.png" fixture-assets/textures/diffuse.png
    068f9912c8ad31898d7c06fb832072f047b8b45a3139f5deaeaca0da75ec832e)
  _stage_dig_input("${CMAKE_SOURCE_DIR}/models/items/wood_pickaxe/model.gltf" fixture-assets/model.gltf
    42bc6a4c244b996a24cf67990894d973d4d92eec55cdbdd193bb8252291c6243)
  _stage_dig_input("${CMAKE_SOURCE_DIR}/models/items/wood_pickaxe/model.bin" fixture-assets/model.bin
    f4fa851f46f87873ae54bbc07cda3979542f38abbb29942b0e8e725e32737eb8)
  add_test(NAME fp_dig_tool_event_lifecycle_driver_test
    COMMAND $<TARGET_FILE:legacy_fp_item_field_driver_test> --fp-dig-tool-event-lifecycle-auto
      "${CMAKE_SOURCE_DIR}"
      "${_dig_root}/fixture.json"
      "${CMAKE_CURRENT_BINARY_DIR}/s5-fp-dig-tool-event-lifecycle/ctest-runs")
  set_tests_properties(fp_dig_tool_event_lifecycle_driver_test PROPERTIES
    LABELS "gpu;integration;rendering;regression"
    ENVIRONMENT "CUBA_VISUAL_BLACK_TRACE=1;CUBATARIUM_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/s5-fp-dig-tool-event-lifecycle/driver-logs"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
  add_test(NAME legacy_physical_cargo_light_driver_test
    COMMAND $<TARGET_FILE:legacy_fp_item_field_driver_test> --legacy-cargo-light-auto
      "${CMAKE_SOURCE_DIR}"
      "${CMAKE_CURRENT_BINARY_DIR}/s5-legacy-physical-cargo/ctest-runs")
  set_tests_properties(legacy_physical_cargo_light_driver_test PROPERTIES
    LABELS "gpu;integration;rendering;lighting;regression"
    ENVIRONMENT "CUBA_VISUAL_BLACK_TRACE=1;CUBATARIUM_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/s5-legacy-physical-cargo/driver-logs"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
  add_test(NAME effect_billboard_field_driver_test
    COMMAND $<TARGET_FILE:legacy_fp_item_field_driver_test> --effect-billboard-field-auto
      "${CMAKE_SOURCE_DIR}"
      "${CMAKE_CURRENT_BINARY_DIR}/s5-effect-billboard/ctest-runs")
  set_tests_properties(effect_billboard_field_driver_test PROPERTIES
    LABELS "gpu;integration;rendering;lighting;regression"
    ENVIRONMENT "CUBATARIUM_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/s5-effect-billboard/driver-logs"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
  add_test(NAME column_light_reconciliation_test
    COMMAND $<TARGET_FILE:world_owned_storage_test> --column-light-reconciliation)
  set_tests_properties(column_light_reconciliation_test PROPERTIES
    LABELS "integration;streaming;regression" TIMEOUT 120)
  if(MSVC)
    add_library(windows_module_tls_fixture SHARED src/Test/WindowsModuleTlsFixtureDll.cpp)
    add_dependencies(async_io_storage_test windows_module_tls_fixture)
  endif()
endif()
endif()

cubatarium_add_test(NAME worldgen_populate_parity_probe
    SOURCES
        ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES}
        src/Test/WorldGenPopulateParityProbe.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog)
if(WIN32)
  target_link_libraries(worldgen_populate_parity_probe dbghelp)
endif()

cubatarium_add_test(NAME worldgen_sets_source_envelope_test
    SOURCES ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES} src/Test/WorldGenSetsSourceEnvelopeTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog
    WIN32_LIBRARIES dbghelp)

if(CUBATARIUM_MSVC_DESKTOP)
  cubatarium_add_test(NAME allocator_owner_source_test
      SOURCES src/Test/AllocatorOwnerSourceTest.cpp
      LIBRARIES glm::glm nlohmann_json::nlohmann_json)
  add_test(NAME allocator_owner_source_test COMMAND $<TARGET_FILE:allocator_owner_source_test>
      ${CMAKE_CURRENT_BINARY_DIR}/allocator-owner-source.json)
  set_tests_properties(allocator_owner_source_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
  add_test(NAME allocator_owner_census_test COMMAND $<TARGET_FILE:allocator_owner_source_test>
      --census ${CMAKE_CURRENT_BINARY_DIR}/allocator-owner-census.json)
  set_tests_properties(allocator_owner_census_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
  cubatarium_add_test(NAME runtime_inline_source_test
      SOURCES ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES} src/Test/RuntimeInlineSourceTest.cpp
      DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
      LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog
      WIN32_LIBRARIES dbghelp)
  add_test(NAME runtime_inline_source_test COMMAND $<TARGET_FILE:runtime_inline_source_test>
      ${CMAKE_CURRENT_BINARY_DIR}/runtime-inline-source.json)
  set_tests_properties(runtime_inline_source_test PROPERTIES LABELS "integration;memory;runtime" TIMEOUT 120)
endif()

cubatarium_add_test(NAME catalog_worker_retirement_test
    SOURCES ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES}
        src/ResourcePacks/BlockMergeRegistry.cpp
        src/ResourcePacks/BlockCatalogMerger.cpp
        src/ResourcePacks/RuntimeBlockOverlay.cpp
        src/ResourcePacks/PlaceholderTextureCache.cpp
        src/World/Chunks/ChunkLoadScheduler.cpp
        src/Test/CatalogWorkerRetirementTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog
    WIN32_LIBRARIES dbghelp)
add_test(NAME catalog_runtime_domain_test
    COMMAND $<TARGET_FILE:catalog_worker_retirement_test> --runtime-domain
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-runtime-domain-unit.json)
set_tests_properties(catalog_runtime_domain_test PROPERTIES LABELS "integration;catalog" TIMEOUT 120)
if(CUBATARIUM_MSVC_DESKTOP)
add_test(NAME allocator_owner_graph_test COMMAND $<TARGET_FILE:catalog_worker_retirement_test>
    --allocator-graph ${CMAKE_CURRENT_BINARY_DIR}/allocator-owner-graph.json)
set_tests_properties(allocator_owner_graph_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
add_test(NAME allocator_worker_threads_test COMMAND $<TARGET_FILE:catalog_worker_retirement_test>
    --allocator-workers ${CMAKE_CURRENT_BINARY_DIR}/allocator-worker-threads.json)
set_tests_properties(allocator_worker_threads_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
add_test(NAME worker_storage_lifetime_test COMMAND $<TARGET_FILE:catalog_worker_retirement_test>
    --worker-storage ${CMAKE_CURRENT_BINARY_DIR}/worker-storage-lifetime.json)
set_tests_properties(worker_storage_lifetime_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 180)
add_test(NAME allocator_returned_controls_test COMMAND $<TARGET_FILE:catalog_worker_retirement_test>
    --returned-controls ${CMAKE_CURRENT_BINARY_DIR}/allocator-returned-controls.json)
set_tests_properties(allocator_returned_controls_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
add_test(NAME generation_producer_retirement_test COMMAND $<TARGET_FILE:catalog_worker_retirement_test>
    --producer-retirement ${CMAKE_CURRENT_BINARY_DIR}/generation-producer-retirement.json)
set_tests_properties(generation_producer_retirement_test PROPERTIES LABELS "integration;memory;ownership" TIMEOUT 120)
endif()
add_test(NAME scheduler_control_refusal_test
    COMMAND $<TARGET_FILE:catalog_worker_retirement_test> --control-refusal
        ${CMAKE_CURRENT_BINARY_DIR}/scheduler-control-refusal.json)
set_tests_properties(scheduler_control_refusal_test PROPERTIES LABELS "integration;memory;streaming" TIMEOUT 120)
add_test(NAME resident_generation_progress_test
    COMMAND $<TARGET_FILE:catalog_worker_retirement_test> --resident-generation-progress
        ${CMAKE_CURRENT_BINARY_DIR}/resident-generation-progress.json)
set_tests_properties(resident_generation_progress_test PROPERTIES LABELS "integration;memory;streaming" TIMEOUT 120)
add_test(NAME generation_buffer_ownership_test
    COMMAND $<TARGET_FILE:catalog_worker_retirement_test> --generation-buffer-ownership
        ${CMAKE_CURRENT_BINARY_DIR}/generation-buffer-ownership.json)
set_tests_properties(generation_buffer_ownership_test PROPERTIES LABELS "integration;memory;streaming" TIMEOUT 40)
add_test(NAME catalog_cooperative_owners_test
    COMMAND $<TARGET_FILE:catalog_worker_retirement_test> --cooperative-owners
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-cooperative-owners.json)
set_tests_properties(catalog_cooperative_owners_test PROPERTIES LABELS "integration;catalog" TIMEOUT 120)

if(TARGET CubatariumObjects_world_core)
  cubatarium_add_test(NAME ownership_round_trip_test
      SOURCES src/Test/OwnershipRoundTripTest.cpp
      LIBRARIES CubatariumCompileConfig ${CUBATARIUM_STATIC_LIBS}
      WIN32_LIBRARIES dbghelp)
  foreach(_source_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
    if(NOT _source_group STREQUAL "src")
      target_sources(ownership_round_trip_test PRIVATE $<TARGET_OBJECTS:CubatariumObjects_${_source_group}>)
    endif()
  endforeach()
  add_test(NAME ownership_round_trip_test COMMAND $<TARGET_FILE:ownership_round_trip_test>)
  set_tests_properties(ownership_round_trip_test PROPERTIES
      LABELS "integration;ownership;creatures" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
  if(MSVC)
    target_compile_options(ownership_round_trip_test PRIVATE /bigobj)
  endif()

  cubatarium_add_test(NAME engine_characterization_test
      SOURCES
          src/Test/EngineCharacterizationTest.cpp
          src/Test/WorldMetadataStoreTest.cpp
          src/Test/AsyncTerrainIoSmTest.cpp
          src/Test/MarkRelitRealTest.cpp
          src/Test/RelightQueueTest.cpp
          src/Test/CooperativeWorldOpsTest.cpp
          src/Test/MultiWorldIsolationTest.cpp
          src/Test/StreamingEmergeCharacterizationTest.cpp
          src/Test/WorldReadinessUnloadTest.cpp
      LIBRARIES CubatariumCompileConfig ${CUBATARIUM_STATIC_LIBS}
      WIN32_LIBRARIES dbghelp)
  foreach(_source_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
    if(NOT _source_group STREQUAL "src")
      target_sources(engine_characterization_test PRIVATE $<TARGET_OBJECTS:CubatariumObjects_${_source_group}>)
    endif()
  endforeach()
  foreach(_char_case IN ITEMS
      block_input_controller
      game_session
      world_operation_runner
      autosave_controller
      world_atmosphere
      world_environment_creatures
      world_item_system
      block_interaction_services
      world_metadata_store
      async_terrain_io_sm
      mark_relit_real
      relight_queue
      cooperative_world_ops
      multi_world_isolation
      fog_pull_in
      soft_defer_empty
      face_debt_repair
      world_readiness_unload)
    add_test(NAME ${_char_case}_test
        COMMAND $<TARGET_FILE:engine_characterization_test> --case=${_char_case})
    set_tests_properties(${_char_case}_test PROPERTIES
        LABELS "unit;characterization"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        TIMEOUT 60)
  endforeach()
endif()

cubatarium_add_test(NAME generation_column_source_test
    SOURCES ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES} src/Test/GenerationColumnSourceTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog
    WIN32_LIBRARIES dbghelp)

# Both programs accept a report path. Keep their fixtures and receipts out
# of the source tree, even across repeated CTest runs in one build directory.
foreach(_report_test IN ITEMS generation_column_source_test catalog_worker_retirement_test)
  add_test(NAME ${_report_test} COMMAND "${CMAKE_COMMAND}"
    "-DPROGRAM=$<TARGET_FILE:${_report_test}>"
    "-DREPORT_ROOT=${CMAKE_CURRENT_BINARY_DIR}/ctest-runs/${_report_test}"
    -P "${CMAKE_SOURCE_DIR}/cmake/Tests/FreshReport.cmake"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  set_tests_properties(${_report_test} PROPERTIES LABELS "unit" TIMEOUT 300)
endforeach()

cubatarium_add_test(NAME worldgen_vegetation_placement_integration_test
    SOURCES
        ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES}
        src/Test/WorldGenVegetationPlacementIntegrationTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog)
if(WIN32)
  target_link_libraries(worldgen_vegetation_placement_integration_test dbghelp)
endif()
