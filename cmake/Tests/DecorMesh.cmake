cubatarium_add_test(NAME decor_mesh_integration_test
    SOURCES
        src/World/Mesh/WorldMeshService.cpp
        src/World/Mesh/EditMeshRemeshPolicy.cpp
        src/Test/WorldMeshServiceCameraStub.cpp
        src/World/IO/BinaryChunkSerializer.cpp
        src/Render/Engine/ShaderManager.cpp
        src/App/Platform/IUPlatformPaths.cpp
        src/Render/Engine/CrossGpuBackend.cpp
        src/Render/Engine/GreedyGpuBackend.cpp
        src/Render/Engine/GreedyGpuPublication.cpp
        src/Render/Engine/GreedyVertexPool.cpp
        src/Render/Engine/MdiVertexPoolStore.cpp
        src/Render/Backend/GpuHotPathFallback.cpp
        src/World/Core/RuntimeTuning.cpp
        src/Render/Lighting/SectionLightDrawTable.cpp
        src/Render/Lighting/SectionLightAtlas.cpp
        src/Render/Lighting/SectionLightBindingTable.cpp
        src/Render/Lighting/SectionRenderLightBindings.cpp
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Lighting/LightUtil.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/World/Lighting/FlatLightingPipeline.cpp
        src/Core/Jobs/JobThreadPool.cpp
        src/App/Platform/WorkerJobKind.cpp
        src/Core/Jobs/JobThreadBudget.cpp
        src/Core/Jobs/PipelineAdmission.cpp
        src/Render/Engine/DistanceFog.cpp
        src/Render/Engine/HorizonFogColor.cpp
        src/Render/Gl/ComputeProgram.cpp
        src/Render/Mesh/AsyncMeshBuilder.cpp
        src/Render/Mesh/ChunkDirtySet.cpp
        src/Render/Mesh/ChunkMeshCache.cpp
    src/Render/Diagnostics/ChunkMeshDirtyForensicTrace.cpp
        src/World/Streaming/ChunkRenderDemand.cpp
        src/World/Diagnostics/JobStageTrace.cpp
        src/Render/Mesh/ChunkMeshRevisionRegistry.cpp
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureStore.cpp
        src/Render/Mesh/MeshCaptureWorker.cpp
        src/Render/Mesh/FluidSurfaceColumnSlice.cpp
        src/Render/Mesh/GpuGreedyOpaqueEmit.cpp
        src/Render/Mesh/GpuGreedyMesher.cpp
        src/Render/Mesh/GpuMeshPipeline.cpp
        src/Render/Mesh/GpuMeshSlotAllocator.cpp
        src/Render/Backend/RenderBackendCaps.cpp
        src/Test/GpuFluidColumnScanPreferStub.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Core/FluidColumnSurfaceQuery.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/App/Platform/Log.cpp
        src/Test/DecorMesh/DecorMeshTestCommon.cpp
        src/Test/DecorMesh/DecorFluidMeshTests.cpp
        src/Test/DecorMesh/MeshCaptureAdmissionTests.cpp
        src/Test/DecorMesh/MeshDirtyHandoffTests.cpp
        src/Test/DecorMesh/PublishedLightRefusalTests.cpp
        src/Test/DecorMesh/MeshSyncRefusalTests.cpp
        src/Test/DecorMesh/GpuBatchStorageDriverTests.cpp
        src/Test/DecorMesh/GpuPackedDriverTests.cpp
        src/Test/DecorMesh/SectionLightBindingDriverTests.cpp
        src/Test/DecorMesh/CatalogMeshOwnersTests.cpp
        src/Test/DecorMesh/DecorMeshIntegrationMain.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json glog::glog OpenGL::GL GLEW::GLEW)
if(WIN32)
    target_link_libraries(decor_mesh_integration_test dbghelp)
    target_include_directories(decor_mesh_integration_test PRIVATE ${CUBATARIUM_GENERATED_DIR})
endif()
add_test(NAME mesh_worker_overflow_refusal_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --mesh-overflow-refusal)
set_tests_properties(mesh_worker_overflow_refusal_test PROPERTIES LABELS "integration;streaming;memory" TIMEOUT 30)
add_test(NAME mesh_dispatch_bound_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --mesh-dispatch-bound)
set_tests_properties(mesh_dispatch_bound_test PROPERTIES LABELS "integration;streaming" TIMEOUT 120)
add_test(NAME mesh_ghost_prune_bound_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --ghost-prune-bound)
set_tests_properties(mesh_ghost_prune_bound_test PROPERTIES LABELS "integration;streaming;memory" TIMEOUT 30)
add_test(NAME mesh_dirty_handoff_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --mesh-dirty-handoff)
set_tests_properties(mesh_dirty_handoff_test PROPERTIES LABELS "integration;streaming;memory" TIMEOUT 30)
add_test(NAME mesh_capture_policy_refusal_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --capture-policy-refusal)
set_tests_properties(mesh_capture_policy_refusal_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_capture_allocation_refusal_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --capture-allocation-refusal)
set_tests_properties(mesh_capture_allocation_refusal_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_capture_worker_handoff_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --capture-worker-handoff)
set_tests_properties(mesh_capture_worker_handoff_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_worker_allocation_refusal_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --mesh-worker-allocation)
set_tests_properties(mesh_worker_allocation_refusal_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 90)
add_test(NAME mesh_pre_credit_memory_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --mesh-pre-credit-memory)
set_tests_properties(mesh_pre_credit_memory_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 30)
add_test(NAME published_light_refusal_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --published-light-refusal)
set_tests_properties(published_light_refusal_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME published_light_cancel_refusal_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --published-light-cancel-refusal)
set_tests_properties(published_light_cancel_refusal_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME published_light_notification_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --published-light-notification)
set_tests_properties(published_light_notification_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_publication_notice_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --mesh-publication-notice)
set_tests_properties(mesh_publication_notice_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_boundary_repair_notice_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --mesh-boundary-and-repair)
set_tests_properties(mesh_boundary_repair_notice_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 90)
add_test(NAME mesh_orphan_first_repair_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --orphan-first-repair)
set_tests_properties(mesh_orphan_first_repair_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_enter_rejected_cpu_repair_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --enter-cpu-repair)
set_tests_properties(mesh_enter_rejected_cpu_repair_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME sync_mesh_dirty_progress_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --sync-mesh-dirty-progress)
set_tests_properties(sync_mesh_dirty_progress_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_soft_defer_hold_admission_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --soft-defer-hold)
set_tests_properties(mesh_soft_defer_hold_admission_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME mesh_cpu_lifecycle_handoff_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --cpu-mesh-handoff)
set_tests_properties(mesh_cpu_lifecycle_handoff_test PROPERTIES
    LABELS "integration;streaming;memory" TIMEOUT 60)
add_test(NAME stale_mesh_dirty_handoff_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --stale-mesh-dirty-handoff)
set_tests_properties(stale_mesh_dirty_handoff_test PROPERTIES LABELS "integration;streaming;memory" TIMEOUT 30)
add_test(NAME catalog_publication_roots_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --catalog-publication-roots
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-publication-roots-cpu.json)
set_tests_properties(catalog_publication_roots_test PROPERTIES
    LABELS "integration;catalog" TIMEOUT 120)
add_test(NAME catalog_mesh_queue_owners_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --catalog-queue-owners
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-mesh-queue-owners.json)
set_tests_properties(catalog_mesh_queue_owners_test PROPERTIES LABELS "integration;catalog" TIMEOUT 120)
add_test(NAME catalog_running_mesh_owner_join_test
    COMMAND "${CMAKE_COMMAND}"
        "-DPROGRAM=$<TARGET_FILE:decor_mesh_integration_test>"
        "-DMODE=--catalog-running-mesh-owner-join"
        "-DREPORT_ROOT=${CMAKE_CURRENT_BINARY_DIR}/s4-running-mesh-catalog-join"
        -P "${CMAKE_SOURCE_DIR}/cmake/Tests/FreshReport.cmake")
set_tests_properties(catalog_running_mesh_owner_join_test PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "integration;catalog;memory;ownership" TIMEOUT 120)
if(NOT ANDROID AND NOT CUBATARIUM_GLES)
  target_link_libraries(decor_mesh_integration_test glfw)
  target_compile_definitions(decor_mesh_integration_test PRIVATE SECTION_LIGHT_BINDING_DRIVER=1 CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  add_test(NAME catalog_publication_roots_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --catalog-publication-roots-driver
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-publication-roots-gl.json)
  set_tests_properties(catalog_publication_roots_driver_test PROPERTIES
    LABELS "gpu;integration;catalog" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_material_visibility_gles_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --face-visibility-gles-driver)
  set_tests_properties(gpu_material_visibility_gles_driver_test PROPERTIES
    LABELS "gpu;integration;gles" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_material_visibility_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --face-visibility-driver)
  set_tests_properties(gpu_material_visibility_driver_test PROPERTIES
    LABELS "gpu;integration" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_legacy_face_storage_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-legacy-face-storage-driver)
  set_tests_properties(gpu_legacy_face_storage_driver_test PROPERTIES
    LABELS "gpu;integration;memory" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_cache_fallback_delivery_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-cache-fallback-delivery-driver)
  set_tests_properties(gpu_cache_fallback_delivery_driver_test PROPERTIES
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_packed_kick_storage_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-kick-storage-driver)
  set_tests_properties(gpu_packed_kick_storage_driver_test PROPERTIES
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_packed_sync_finish_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-sync-finish-driver)
  set_tests_properties(gpu_packed_sync_finish_driver_test PROPERTIES
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_packed_async_range_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-async-range-driver)
  add_test(NAME gpu_packed_histogram_range_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-histogram-range-driver)
  set_tests_properties(gpu_packed_histogram_range_driver_test PROPERTIES
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120
    ENVIRONMENT "CUBATARIUM_GPU_OPAQUE_SORT=1")
  add_test(NAME gpu_packed_mutable_read_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-mutable-read-driver)
  add_test(NAME gpu_packed_host_phase_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-host-phase-driver
      "${CMAKE_CURRENT_BINARY_DIR}/s4-packed-host-phase-join/ordinary-phases.jsonl")
  add_test(NAME gpu_packed_host_phase_histogram_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-host-phase-histogram-driver
      "${CMAKE_CURRENT_BINARY_DIR}/s4-packed-host-phase-join/histogram-phases.jsonl")
  add_test(NAME gpu_packed_active_worker_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-active-worker-driver
      "${CMAKE_CURRENT_BINARY_DIR}/s4-packed-active-worker/active-worker.jsonl")
  set_tests_properties(gpu_packed_active_worker_driver_test PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_packed_active_cohort_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-active-cohort-driver
      "${CMAKE_CURRENT_BINARY_DIR}/s4-packed-active-cohort/cohort.jsonl")
  set_tests_properties(gpu_packed_active_cohort_driver_test PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_packed_stock_transient_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-packed-stock-transient-driver
      "${CMAKE_CURRENT_BINARY_DIR}/s4-stock-transient-join/transient.jsonl")
  set_tests_properties(gpu_packed_stock_transient_driver_test PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  set_tests_properties(gpu_packed_host_phase_driver_test
    gpu_packed_host_phase_histogram_driver_test PROPERTIES
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  set_tests_properties(gpu_packed_host_phase_histogram_driver_test PROPERTIES
    ENVIRONMENT "CUBATARIUM_GPU_OPAQUE_SORT=1")
  set_tests_properties(gpu_packed_mutable_read_driver_test PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "gpu;integration;memory;streaming"
    TIMEOUT 120 SKIP_RETURN_CODE 77)
  set_tests_properties(gpu_packed_async_range_driver_test PROPERTIES
    LABELS "gpu;integration;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME section_render_light_bindings_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --light-binding-driver)
  set_tests_properties(section_render_light_bindings_driver_test PROPERTIES
    LABELS "gpu;integration" SKIP_RETURN_CODE 77 TIMEOUT 60)
  add_test(NAME gpu_geometry_light_lifecycle_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --gpu-geometry-light-lifecycle-driver)
  set_tests_properties(gpu_geometry_light_lifecycle_driver_test PROPERTIES
    LABELS "gpu;integration;streaming" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME gpu_packed_settings_handoff_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-settings-handoff-driver)
  set_tests_properties(gpu_packed_settings_handoff_driver_test PROPERTIES
    LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 120)
  add_test(NAME gpu_packed_publication_notice_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-publication-notice-driver)
  set_tests_properties(gpu_packed_publication_notice_driver_test PROPERTIES
    LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME gpu_packed_boundary_notice_driver_test
      COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-boundary-notice-driver)
  set_tests_properties(gpu_packed_boundary_notice_driver_test PROPERTIES
      LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME gpu_packed_parked_repair_driver_test
      COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-parked-repair-driver)
  set_tests_properties(gpu_packed_parked_repair_driver_test PROPERTIES
      LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME gpu_packed_first_reject_driver_test
      COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-first-reject-driver)
  set_tests_properties(gpu_packed_first_reject_driver_test PROPERTIES
      LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME gpu_packed_stale_dark_reject_driver_test
      COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-stale-dark-driver)
  set_tests_properties(gpu_packed_stale_dark_reject_driver_test PROPERTIES
      LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME gpu_packed_expired_lit_reject_driver_test
      COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-expired-lit-driver)
  set_tests_properties(gpu_packed_expired_lit_reject_driver_test PROPERTIES
      LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME gpu_packed_live_lit_reject_driver_test
      COMMAND $<TARGET_FILE:decor_mesh_integration_test> --packed-live-lit-driver)
  set_tests_properties(gpu_packed_live_lit_reject_driver_test PROPERTIES
      LABELS "gpu;integration;streaming;memory" SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME cross_light_bindings_gles_driver_test
    COMMAND $<TARGET_FILE:decor_mesh_integration_test> --cross-light-gles-driver)
  set_tests_properties(cross_light_bindings_gles_driver_test PROPERTIES
    LABELS "gpu;integration;gles" SKIP_RETURN_CODE 77 TIMEOUT 120)
endif()
