cubatarium_add_test(NAME mesh_schedule_retry_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Mesh/Contracts/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureWorker.cpp
        src/Test/MeshScheduleRetryTest.cpp
    DEFINITIONS CUBATARIUM_CAPTURE_WORKER_FIXTURE=1
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME column_job_graph_stage_test
    SOURCES
        src/Test/ColumnJobGraphStageTest.cpp)

cubatarium_add_test(NAME fluid_worldgen_seal_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/WorldGen/Stages/WorldGenStages.cpp
        src/WorldGen/Sampling/AquiferSampler.cpp
        src/WorldGen/Core/WorldGenContext.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/Test/ChunkLightingTestStubs.cpp
        src/Test/FluidWorldGenSealTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME ravine_carver_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/WorldGen/Core/WorldGenContext.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/WorldGen/Features/RavineCarver.cpp
        src/Test/RavineCarverTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME valley_carver_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/WorldGen/Core/WorldGenContext.cpp
        src/WorldGen/Sampling/ClimateSampler.cpp
        src/WorldGen/Sampling/TerrainClimateMapper.cpp
        src/WorldGen/Features/ValleyCarver.cpp
        src/WorldGen/Features/LakeCarver.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/Test/ValleyCarverTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME mudflow_erosion_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/WorldGen/Core/WorldGenContext.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/WorldGen/Stages/MudflowErosion.cpp
        src/Test/MudflowErosionTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME density_refine_parity_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Core/Memory/StbiImageCodec.cpp
        src/WorldGen/Sampling/BiomeSampler.cpp
        src/WorldGen/Sampling/ClimateSampler.cpp
        src/WorldGen/Sampling/TerrainClimateMapper.cpp
        src/WorldGen/Sampling/OverworldHeightSampler.cpp
        src/WorldGen/Sampling/DensityRouter.cpp
        src/WorldGen/Sampling/DensityFieldSampler.cpp
        src/WorldGen/Sampling/AquiferSampler.cpp
        src/WorldGen/Sampling/ColumnSample.cpp
        src/WorldGen/Sampling/CoarseHeightCache.cpp
        src/WorldGen/Features/CaveDepthBand.cpp
        src/Test/DensityRefineParityTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME worldgen_surface_perf_probe
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Core/Memory/StbiImageCodec.cpp
        src/WorldGen/Sampling/DensityRouter.cpp
        src/WorldGen/Sampling/DensityFieldSampler.cpp
        src/WorldGen/Sampling/ClimateSampler.cpp
        src/WorldGen/Sampling/TerrainClimateMapper.cpp
        src/WorldGen/Features/CaveDepthBand.cpp
        src/Test/WorldGenSurfacePerfProbe.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME noise_permutation_cache_test
    SOURCES
        src/Test/NoisePermutationCacheTest.cpp
    LIBRARIES cubatarium_content)
if(CUBATARIUM_MSVC_DESKTOP)
  cubatarium_add_test(NAME noise_storage_source_test
      SOURCES src/Test/NoiseStorageSourceTest.cpp
      LIBRARIES cubatarium_content nlohmann_json::nlohmann_json)
  add_test(NAME noise_storage_source_test COMMAND $<TARGET_FILE:noise_storage_source_test>
      ${CMAKE_CURRENT_BINARY_DIR}/noise-storage-source.json)
  set_tests_properties(noise_storage_source_test PROPERTIES LABELS "integration;memory;noise" TIMEOUT 120)
endif()

cubatarium_add_test(NAME chunk_buffer_capture_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/ChunkBufferCaptureTest.cpp
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME worldgen_smoothness_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/WorldGen/Core/WorldGenContext.cpp
        src/WorldGen/Sampling/DensityRouter.cpp
        src/WorldGen/Sampling/DensityFieldSampler.cpp
        src/WorldGen/Sampling/BiomeSampler.cpp
        src/WorldGen/Sampling/ClimateSampler.cpp
        src/WorldGen/Sampling/TerrainClimateMapper.cpp
        src/WorldGen/Sampling/OverworldHeightSampler.cpp
        src/WorldGen/Sampling/ColumnSample.cpp
        src/WorldGen/Sampling/CoarseHeightCache.cpp
        src/WorldGen/Features/CaveDepthBand.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/Test/WorldGenSmoothnessTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME worldgen_vegetation_placement_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/WorldGen/Stages/WorldGenStages.cpp
        src/WorldGen/Sampling/AquiferSampler.cpp
        src/WorldGen/Core/WorldGenContext.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/WorldGen/Features/ObjectPlacementConstraints.cpp
        src/Core/Platform/Log.cpp
        src/Test/WorldGenVegetationPlacementTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog)

cubatarium_add_test(NAME worldgen_cave_depth_test
    SOURCES
        src/WorldGen/Features/CaveDepthBand.cpp
        src/Test/WorldGenCaveDepthTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME worldgen_aquifer_test
    SOURCES
        src/WorldGen/Sampling/AquiferSampler.cpp
        src/Test/WorldGenAquiferTest.cpp
    LIBRARIES cubatarium_content glm::glm)

set(WORLDGEN_PIPELINE_TEST_SOURCES
    ${PHYSICS_MATERIAL_UNIT_SOURCES}
    src/World/Physics/FluidSpreadSystem.cpp
    src/WorldGen/Stages/WorldGenStages.cpp
    src/WorldGen/Sampling/AquiferSampler.cpp
    src/WorldGen/Core/WorldGenContext.cpp
    src/Core/Memory/StbiImageCodec.cpp)

cubatarium_add_test(NAME worldgen_fluid_vegetation_pipeline_test
    SOURCES
        ${WORLDGEN_PIPELINE_TEST_SOURCES}
        src/Test/ChunkLightingTestStubs.cpp
        src/Test/WorldGenFluidVegetationPipelineTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME worldgen_hills_vegetation_gate_test
    SOURCES
        src/Test/WorldGenHillsVegetationGateTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME chunk_generation_registry_test
    SOURCES
        src/Test/ChunkGenerationRegistryTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME stbi_source_envelope_test
    SOURCES src/Test/StbiSourceEnvelopeTest.cpp src/Core/Memory/StbiImageCodec.cpp src/Core/Memory/StbiPngEncoder.cpp
    DEFINITIONS CUBA_STBI_SOURCE_ENVELOPE_TEST
    LIBRARIES nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME catalog_json_source_envelope_test
    SOURCES src/Test/CatalogJsonSourceEnvelopeTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME worldgen_biome_features_test
    SOURCES
        src/Core/Memory/StbiImageCodec.cpp
        src/Test/WorldGenBiomeFeaturesTest.cpp
    LIBRARIES cubatarium_content glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME worldgen_structure_slope_gate_test
    SOURCES
        ${WORLDGEN_PIPELINE_TEST_SOURCES}
        src/WorldGen/Features/ObjectPlacementConstraints.cpp
        src/Core/Platform/Log.cpp
        src/Test/WorldGenStructureSlopeGateTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json glog::glog
    WIN32_LIBRARIES dbghelp)

cubatarium_add_test(NAME worldgen_scatter_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/Test/WorldGenScatterTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME worldgen_scatter_block_resolve_test
    SOURCES
        src/Core/Platform/Log.cpp
        src/World/Objects/ObjectLibrary.cpp
        src/Blocks/BlockRegistry.cpp
        src/ResourcePacks/BlockMergeRegistry.cpp
        src/ResourcePacks/BlockCatalogMerger.cpp
        src/ResourcePacks/RuntimeBlockOverlay.cpp
        src/ResourcePacks/ResourcePack.cpp
        src/ResourcePacks/PlaceholderTextureCache.cpp
        src/Render/Textures/TextureBase.cpp
        src/Render/Textures/TextureCube.cpp
        src/Render/Textures/BlockTextureLookup.cpp
        src/World/Physics/MaterialReactionRulesRegistry.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/WorldGen/Core/WorldGenSets.cpp
        src/Test/WorldGenScatterBlockResolveTest.cpp
    LIBRARIES cubatarium_content glm::glm nlohmann_json::nlohmann_json OpenGL::GL GLEW::GLEW glog::glog)
if(CUBATARIUM_MSVC_DESKTOP)
  target_compile_options(worldgen_scatter_block_resolve_test PRIVATE "$<$<CONFIG:Release>:/bigobj>")
endif()
add_test(NAME catalog_owner_composition_test
    COMMAND $<TARGET_FILE:worldgen_scatter_block_resolve_test> --catalog-owner-composition
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-owner-composition.json)
set_tests_properties(catalog_owner_composition_test PROPERTIES LABELS "integration;catalog" TIMEOUT 120)
if(CUBATARIUM_MSVC_DESKTOP)
  add_test(NAME pipeline_weak_shell_test
      COMMAND $<TARGET_FILE:worldgen_scatter_block_resolve_test> --pipeline-weak-shells
          ${CMAKE_CURRENT_BINARY_DIR}/pipeline-weak-shell.json)
  set_tests_properties(pipeline_weak_shell_test PROPERTIES LABELS "integration;memory;catalog" TIMEOUT 120)
endif()
add_test(NAME catalog_settings_owner_binding_test
    COMMAND $<TARGET_FILE:worldgen_scatter_block_resolve_test> --settings-owner-binding
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-settings-owner-binding.json)
add_test(NAME catalog_cpu_texture_owner_binding_test
    COMMAND $<TARGET_FILE:worldgen_scatter_block_resolve_test> --texture-owner-binding
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-cpu-texture-owner-binding.json)
add_test(NAME catalog_prefab_owner_binding_test
    COMMAND $<TARGET_FILE:worldgen_sets_source_envelope_test> --prefab-owner-binding
        ${CMAKE_CURRENT_BINARY_DIR}/catalog-prefab-owner-binding.json)
set_tests_properties(catalog_settings_owner_binding_test catalog_cpu_texture_owner_binding_test catalog_prefab_owner_binding_test
    PROPERTIES LABELS "integration;catalog" TIMEOUT 120)
