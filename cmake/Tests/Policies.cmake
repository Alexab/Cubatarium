# CTest registry (M01 / A14): unit/streaming/policy gates must run, not only build.
cubatarium_add_test(NAME job_admission_lifetime_test
    SOURCES
        src/Test/JobAdmissionLifetimeTest.cpp
        src/Core/Jobs/JobThreadPool.cpp
        src/Core/Jobs/JobThreadBudget.cpp
        src/Core/Jobs/PipelineAdmission.cpp
    LIBRARIES Threads::Threads)
cubatarium_add_test(NAME chunk_input_stamp_test
    SOURCES
        src/Test/ChunkInputStampTest.cpp
        src/World/Chunks/Chunk.cpp
        src/World/Math/FluidCellState.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME light_sample_prediction_test
    SOURCES
        src/Test/LightSamplePredictionTest.cpp
        src/World/Math/GridMath.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME inputs_still_valid_visual_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Test/InputsStillValidVisualTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
if(NOT ANDROID AND NOT CUBATARIUM_GLES)
  add_executable(gpu_relight_snapshot_driver_test
    ${PHYSICS_MATERIAL_UNIT_SOURCES}
    src/Blocks/BlockDefinitionStorage.cpp
    src/World/Lighting/LightUtil.cpp
    src/World/Lighting/ChunkRelightSnapshot.cpp
    src/World/Lighting/ChunkLighting.cpp
    src/World/Lighting/FullLightingPipeline.cpp
    src/World/Lighting/GpuLightTransport.cpp
    src/Test/GpuRelightSnapshotDriverTest.cpp)
  target_include_directories(gpu_relight_snapshot_driver_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_compile_definitions(gpu_relight_snapshot_driver_test PRIVATE ${PHYSICS_LIGHT_REGISTRY_DEF})
  target_link_libraries(gpu_relight_snapshot_driver_test PRIVATE
    glm::glm nlohmann_json::nlohmann_json GLEW::GLEW OpenGL::GL glfw)
  if(WIN32)
    target_compile_definitions(gpu_relight_snapshot_driver_test PRIVATE GLEW_STATIC)
  endif()
  add_test(NAME gpu_relight_snapshot_driver_test COMMAND $<TARGET_FILE:gpu_relight_snapshot_driver_test>)
  set_tests_properties(gpu_relight_snapshot_driver_test PROPERTIES
    LABELS "gpu;integration;lighting;streaming" SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_test(NAME gpu_relight_snapshot_gl33_driver_test
    COMMAND $<TARGET_FILE:gpu_relight_snapshot_driver_test> --gl33)
  set_tests_properties(gpu_relight_snapshot_gl33_driver_test PROPERTIES
    LABELS "gpu;integration;lighting;streaming" SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_executable(gpu_light_transport_driver_test
    src/World/Lighting/GpuLightTransport.cpp
    src/Test/GpuLightTransportDriverTest.cpp)
  target_include_directories(gpu_light_transport_driver_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(gpu_light_transport_driver_test PRIVATE GLEW::GLEW OpenGL::GL glfw)
  if(WIN32)
    target_compile_definitions(gpu_light_transport_driver_test PRIVATE GLEW_STATIC)
  endif()
  add_test(NAME gpu_light_transport_driver_test COMMAND $<TARGET_FILE:gpu_light_transport_driver_test>)
  set_tests_properties(gpu_light_transport_driver_test PROPERTIES
    LABELS "gpu;integration;lighting" SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_executable(section_light_atlas_driver_test
    src/Render/Lighting/SectionLightAtlas.cpp
    src/Render/Lighting/SectionLightBindingTable.cpp
    src/Render/Pipeline/GlStateScope.cpp
    src/Test/SectionLightAtlasDriverTest.cpp)
  target_include_directories(section_light_atlas_driver_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(section_light_atlas_driver_test PRIVATE
    glm::glm GLEW::GLEW OpenGL::GL glfw nlohmann_json::nlohmann_json)
  add_test(NAME section_light_atlas_driver_test
    COMMAND $<TARGET_FILE:section_light_atlas_driver_test>)
  set_tests_properties(section_light_atlas_driver_test PROPERTIES
    LABELS "gpu;integration" SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_test(NAME section_light_atlas_gles_driver_test
    COMMAND $<TARGET_FILE:section_light_atlas_driver_test> --gles)
  set_tests_properties(section_light_atlas_gles_driver_test PROPERTIES
    LABELS "gpu;integration;gles" SKIP_RETURN_CODE 77 TIMEOUT 30)
  if(WIN32)
    target_compile_definitions(section_light_atlas_driver_test PRIVATE GLEW_STATIC)
  endif()
  add_executable(bound_section_light_probe_driver_test
    src/Render/Lighting/SectionLightAtlas.cpp
    src/Render/Lighting/SectionLightBindingTable.cpp
    src/Render/Lighting/SectionLightDrawTable.cpp
    src/Test/BoundSectionLightProbeDriverTest.cpp)
  target_include_directories(bound_section_light_probe_driver_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(bound_section_light_probe_driver_test PRIVATE
    glm::glm GLEW::GLEW OpenGL::GL glfw nlohmann_json::nlohmann_json)
  if(WIN32)
    target_compile_definitions(bound_section_light_probe_driver_test PRIVATE GLEW_STATIC)
  endif()
  add_test(NAME bound_section_light_probe_driver_test COMMAND $<TARGET_FILE:bound_section_light_probe_driver_test>)
  set_tests_properties(bound_section_light_probe_driver_test PROPERTIES LABELS "gpu;integration" SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_test(NAME fp_tool_depth_readback_state_driver_test
    COMMAND $<TARGET_FILE:bound_section_light_probe_driver_test> --fp-tool-depth-readback-state-auto
      "${CMAKE_CURRENT_BINARY_DIR}/s5-fp-depth-readback-state/ctest-runs")
  set_tests_properties(fp_tool_depth_readback_state_driver_test PROPERTIES
    LABELS "gpu;integration;regression" SKIP_RETURN_CODE 77 TIMEOUT 30)
  add_executable(greedy_vertex_pool_production_test
    src/Render/Lighting/SectionLightDrawTable.cpp
    src/Test/GreedyVertexPoolProductionTest.cpp
    src/Test/GreedyVertexPoolDriverTest.cpp
    src/Render/Engine/GreedyVertexPool.cpp
    src/Render/Engine/GreedyGpuPublication.cpp
    src/Render/Mesh/ChunkMeshRevisionRegistry.cpp
    src/World/Diagnostics/JobStageTrace.cpp
    src/World/Streaming/ChunkRenderDemand.cpp)
  target_include_directories(greedy_vertex_pool_production_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(greedy_vertex_pool_production_test PRIVATE
    glm::glm GLEW::GLEW OpenGL::GL glog::glog glfw)
  add_test(NAME greedy_vertex_pool_driver_test
    COMMAND $<TARGET_FILE:greedy_vertex_pool_production_test> --driver)
  set_tests_properties(greedy_vertex_pool_driver_test PROPERTIES
    LABELS "gpu;integration" SKIP_RETURN_CODE 77 TIMEOUT 30)
  if(WIN32)
    target_compile_definitions(greedy_vertex_pool_production_test PRIVATE GLEW_STATIC)
  endif()
  # Audit 2026-09-16 publication ownership counterexamples (R01–R04).
  # WILL_FAIL until S1 (R01) + S2 (empty/reorder) land; still executes as stop-criterion.
  add_executable(publication_audit
    src/Render/Lighting/SectionLightDrawTable.cpp
    docs/streaming/audit_2026_09_16/PublicationRepro.cpp
    src/Render/Engine/GreedyVertexPool.cpp
    src/Render/Engine/GreedyGpuPublication.cpp
    src/Render/Mesh/ChunkMeshRevisionRegistry.cpp
    src/World/Diagnostics/JobStageTrace.cpp
    src/World/Streaming/ChunkRenderDemand.cpp)
  target_include_directories(publication_audit PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(publication_audit PRIVATE
    glm::glm GLEW::GLEW OpenGL::GL glog::glog glfw)
  if(WIN32)
    target_compile_definitions(publication_audit PRIVATE GLEW_STATIC)
  endif()
  add_test(NAME publication_audit COMMAND $<TARGET_FILE:publication_audit>)
  set_tests_properties(publication_audit PROPERTIES
    LABELS "unit;streaming;audit" TIMEOUT 30)

  # A21: CurrentContractRepro — remaining audit counters after P1/P2.
  add_executable(current_contract_repro
    docs/streaming/audit_2026_09_21/CurrentContractRepro.cpp
    src/World/Core/BlockWorld.cpp
    src/World/Core/IUBlockWriter.cpp
    src/World/Chunks/ChunkManager.cpp
    src/World/Chunks/Chunk.cpp
    src/World/Chunks/ChunkBuffer.cpp
    src/World/Math/GridMath.cpp
    src/World/Math/FluidCellState.cpp
    src/Blocks/BlockDefinitionStorage.cpp
    src/Blocks/BlockDefinition.cpp
    src/Core/Jobs/PipelineAdmission.cpp
    src/Render/Mesh/ChunkMeshSnapshot.cpp
    src/Render/Mesh/MeshCaptureStore.cpp)
  target_include_directories(current_contract_repro PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(current_contract_repro PRIVATE glm::glm)
  add_test(NAME current_contract_repro COMMAND $<TARGET_FILE:current_contract_repro>)
  set_tests_properties(current_contract_repro PROPERTIES
    LABELS "unit;streaming;audit;a21"
    TIMEOUT 60)
endif()
