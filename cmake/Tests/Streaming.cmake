cubatarium_add_test(NAME streaming_render_ready_invariants_test
    SOURCES
        src/Test/StreamingRenderReadyInvariantsTest.cpp
        src/World/Streaming/ColumnFlowScheduler.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME mesh_neighbor_policy_test
    SOURCES
        src/Test/MeshNeighborPolicyTest.cpp
        src/World/Math/GridMath.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME environment_registry_test
    SOURCES src/Test/EnvironmentRegistryTest.cpp)

cubatarium_add_test(NAME dense_sky_rows_test
    SOURCES src/Test/DenseSkyRowsTest.cpp)

cubatarium_add_test(NAME mesh_publish_contract_test
    SOURCES
        src/Test/MeshPublishContractTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME standing_readiness_sample_test
    SOURCES
        src/Test/StandingReadinessSampleTest.cpp
    LIBRARIES glm::glm)
add_test(NAME standing_readiness_sample_test
    COMMAND $<TARGET_FILE:standing_readiness_sample_test>)
set_tests_properties(standing_readiness_sample_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME miss_first_mesh_class_test
    SOURCES
        src/Test/MissFirstMeshClassTest.cpp
        src/World/Streaming/EnterVisualGate.cpp
        src/World/Streaming/MemoryBudgetController.cpp
        src/World/Math/GridMath.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME mark_relit_characterization_test
    SOURCES
        src/Test/MarkRelitCharacterizationTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME mesh_light_stale_policy_test
    SOURCES
        src/Test/MeshLightStalePolicyTest.cpp)

cubatarium_add_test(NAME relight_install_planner_test
    SOURCES
        src/Test/RelightInstallPlannerTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME section_light_field_ownership_test
    SOURCES
        src/Test/SectionLightFieldOwnershipTest.cpp
        src/World/Chunks/Chunk.cpp
        src/World/Chunks/ChunkManager.cpp
        src/World/Math/FluidCellState.cpp
        src/World/Math/GridMath.cpp
    LIBRARIES glm::glm)
add_test(NAME section_light_field_ownership_test
    COMMAND $<TARGET_FILE:section_light_field_ownership_test>)
set_tests_properties(section_light_field_ownership_test PROPERTIES LABELS "unit;lighting;streaming")

cubatarium_add_test(NAME chunk_render_demand_test
    SOURCES
        src/Test/ChunkRenderDemandTest.cpp
        src/World/Streaming/ChunkRenderDemand.cpp
        src/World/Math/GridMath.cpp
        src/World/Chunks/Chunk.cpp
        src/World/Math/FluidCellState.cpp
        src/World/Diagnostics/JobStageTrace.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME async_relight_lifecycle_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Blocks/BlockDefinitionStorage.cpp
        src/World/Lighting/LightUtil.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/World/Lighting/AsyncRelightBuilder.cpp
        src/World/Diagnostics/JobStageTrace.cpp
        src/Core/Jobs/JobThreadPool.cpp
        src/Core/Jobs/JobThreadBudget.cpp
        src/Core/Jobs/PipelineAdmission.cpp
        src/App/Platform/WorkerJobKind.cpp
        src/Test/AsyncRelightLifecycleTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

if(CUBATARIUM_MSVC_DESKTOP)
  cubatarium_add_test(NAME log_allocation_lifecycle_test
      SOURCES src/App/Platform/Log.cpp src/App/Platform/WorkerJobKind.cpp src/WorldGen/Core/Noise.cpp src/Test/LogAllocationLifecycleTest.cpp
      LIBRARIES glog::glog nlohmann_json::nlohmann_json
      WIN32_LIBRARIES dbghelp)
  add_test(NAME log_allocation_lifecycle_test COMMAND $<TARGET_FILE:log_allocation_lifecycle_test>
      ${CMAKE_CURRENT_BINARY_DIR}/log-allocation-lifecycle.json)
  set_tests_properties(log_allocation_lifecycle_test PROPERTIES LABELS "integration;memory;logging" TIMEOUT 120)
  add_test(NAME log_runtime_source_test COMMAND $<TARGET_FILE:log_allocation_lifecycle_test>
      --source-profile ${CMAKE_CURRENT_BINARY_DIR}/log-runtime-source.json)
  set_tests_properties(log_runtime_source_test PROPERTIES LABELS "integration;memory;logging" TIMEOUT 120)
  add_test(NAME glog_resource_source_test COMMAND $<TARGET_FILE:log_allocation_lifecycle_test>
      --resources ${CMAKE_CURRENT_BINARY_DIR}/glog-resource-source.json)
  set_tests_properties(glog_resource_source_test PROPERTIES LABELS "integration;memory;logging" TIMEOUT 120)
endif()
add_test(NAME async_relight_lifecycle_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test>)
set_tests_properties(async_relight_lifecycle_test PROPERTIES TIMEOUT 20)
add_test(NAME async_relight_storage_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --storage)
set_tests_properties(async_relight_storage_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
add_test(NAME async_relight_resize_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --resize)
set_tests_properties(async_relight_resize_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
add_test(NAME async_relight_overflow_refusal_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --overflow-refusal)
set_tests_properties(async_relight_overflow_refusal_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
add_test(NAME async_relight_pipeline_storage_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --pipeline-storage)
set_tests_properties(async_relight_pipeline_storage_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
if(CUBATARIUM_MSVC_DESKTOP)
  add_test(NAME async_relight_working_storage_test
      COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --working-storage)
  set_tests_properties(async_relight_working_storage_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
endif()
add_test(NAME async_relight_capture_domain_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --capture-domain)
set_tests_properties(async_relight_capture_domain_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 30)
add_test(NAME relight_compute_storage_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --compute-storage)
set_tests_properties(relight_compute_storage_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
add_test(NAME relight_retry_pressure_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --retry-pressure)
set_tests_properties(relight_retry_pressure_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
add_test(NAME relight_retry_retirement_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --retry-retirement)
set_tests_properties(relight_retry_retirement_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
if(CUBATARIUM_MSVC_DESKTOP)
  add_test(NAME air_relight_install_test
      COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --air-field-install)
  set_tests_properties(air_relight_install_test PROPERTIES LABELS "integration;lighting;memory" TIMEOUT 20)
endif()
add_test(NAME catalog_relight_queue_owners_test
    COMMAND $<TARGET_FILE:async_relight_lifecycle_test> --catalog-queue-owners
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-relight-queue-owners.json)
set_tests_properties(catalog_relight_queue_owners_test PROPERTIES LABELS "integration;catalog" TIMEOUT 120)

cubatarium_add_test(NAME relight_result_install_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Blocks/BlockDefinitionStorage.cpp
        src/World/Lighting/LightUtil.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/World/Streaming/ChunkRenderDemand.cpp
        src/World/Diagnostics/JobStageTrace.cpp
        src/Test/RelightResultInstallTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

add_test(NAME pending_light_coverage_test
    COMMAND $<TARGET_FILE:relight_result_install_test> --pending-coverage)
set_tests_properties(pending_light_coverage_test PROPERTIES LABELS "unit;streaming;lighting")
add_test(NAME light_calculation_certificate_test
    COMMAND $<TARGET_FILE:relight_result_install_test> --light-proof)
set_tests_properties(light_calculation_certificate_test PROPERTIES LABELS "unit;streaming;lighting")
add_test(NAME section_light_geometry_test
    COMMAND $<TARGET_FILE:relight_result_install_test> --geometry-halo)
set_tests_properties(section_light_geometry_test PROPERTIES LABELS "unit;streaming;lighting;cpu")
add_test(NAME section_light_job_order_test
    COMMAND $<TARGET_FILE:relight_result_install_test> --job-order)
set_tests_properties(section_light_job_order_test PROPERTIES LABELS "unit;streaming;lighting;cpu" TIMEOUT 120)
add_test(NAME demanded_air_lifetime_test
    COMMAND $<TARGET_FILE:relight_result_install_test> --demand-air)
set_tests_properties(demanded_air_lifetime_test PROPERTIES LABELS "unit;streaming;lighting;cpu" TIMEOUT 30)
add_test(NAME section_skylight_frontier_test
    COMMAND $<TARGET_FILE:relight_result_install_test> --sky-frontier)
set_tests_properties(section_skylight_frontier_test PROPERTIES LABELS "unit;streaming;lighting;cpu" TIMEOUT 30)

cubatarium_add_test(NAME gpu_skylight_seed_fluid_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Blocks/BlockDefinitionStorage.cpp
        src/World/Lighting/LightUtil.cpp
        src/World/Lighting/GpuSkylightColumnSeed.cpp
        src/Test/GpuSkylightSeedFluidTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME required_data_coverage_test
    SOURCES src/Test/RequiredDataCoverageTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME mark_relit_integration_test
    SOURCES
        src/Test/MarkRelitIntegrationTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME focus_ingress_policy_test
    SOURCES
        src/Test/FocusIngressPolicyTest.cpp)

cubatarium_add_test(NAME nearest_visible_slice_test
    SOURCES src/Test/NearestVisibleSliceTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME frame_streaming_budget_test
    SOURCES
        src/Test/FrameStreamingBudgetTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME idle_recovery_policy_test
    SOURCES
        src/Test/IdleRecoveryPolicyTest.cpp)

cubatarium_add_test(NAME seed_decision_policy_test
    SOURCES
        src/Test/SeedDecisionPolicyTest.cpp)

cubatarium_add_test(NAME column_desired_stage_test
    SOURCES
        src/Test/ColumnDesiredStageTest.cpp)

cubatarium_add_test(NAME cruise_sot_phase_test
    SOURCES
        src/Test/CruiseSoTPhaseTest.cpp
        src/World/Streaming/ColumnRecordCoordinator.cpp
    LIBRARIES glm::glm glog::glog)

cubatarium_add_test(NAME visible_black_attribution_test
    SOURCES
        src/Test/VisibleBlackAttributionTest.cpp)

cubatarium_add_test(NAME draw_oracle_gate_test
    SOURCES
        src/Test/DrawOracleGateTest.cpp)

cubatarium_add_test(NAME block_catalog_queries_test
    SOURCES
        src/Test/BlockCatalogQueriesTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME mesh_inputs_catalog_test
    SOURCES
        src/Test/MeshInputsCatalogTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME normal_shutdown_test
    SOURCES
        src/Test/NormalShutdownTest.cpp
        src/Core/Jobs/JobThreadPool.cpp
        src/App/Platform/WorkerJobKind.cpp
        src/Core/Jobs/JobThreadBudget.cpp)

cubatarium_add_test(NAME frame_deadline_test
    SOURCES
        src/Test/FrameDeadlineTest.cpp)

cubatarium_add_test(NAME streamer_deadline_policy_test
    SOURCES
        src/Test/StreamerDeadlinePolicyTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME streamer_amortize_policy_test
    SOURCES
        src/Test/StreamerAmortizePolicyTest.cpp)

cubatarium_add_test(NAME sticky_overlay_remesh_policy_test
    SOURCES
        src/Test/StickyOverlayRemeshPolicyTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME column_emerge_bump_test
    SOURCES
        src/Test/ColumnEmergeBumpTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME visual_ready_for_ring_policy_test
    SOURCES
        src/Test/VisualReadyForRingPolicyTest.cpp)

cubatarium_add_test(NAME frustum_clip_test
    SOURCES
        src/Test/FrustumClipTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME column_flow_scheduler_test
    SOURCES
        src/Test/ColumnFlowSchedulerTest.cpp
        src/World/Streaming/ColumnFlowScheduler.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME column_scheduler_audit_repro
    SOURCES
        tools/research/ColumnSchedulerAuditRepro.cpp
        src/World/Streaming/ColumnFlowScheduler.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME edit_mesh_remesh_policy_test
    SOURCES
        src/Test/EditMeshRemeshPolicyTest.cpp
        src/World/Mesh/EditMeshRemeshPolicy.cpp
        src/World/Math/GridMath.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME dig_seam_queue_test
    SOURCES
        src/Test/DigSeamQueueTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME render_backend_factory_test
    SOURCES
        src/Test/RenderBackendFactoryTest.cpp
        src/Render/Backend/RenderBackendSelect.cpp
        src/Render/Backend/RenderBackendCaps.cpp)
