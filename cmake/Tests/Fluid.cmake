cubatarium_add_test(NAME fluid_tuning_defaults_test
    SOURCES
        src/World/Core/RuntimeTuning.cpp
        src/Test/FluidTuningDefaultsTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME fluid_block_resolver_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidBlockResolverTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_flood_service_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidFloodServiceTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_tick_governor_test
    SOURCES
        src/Test/FluidTickGovernorTest.cpp)
add_test(NAME fluid_tick_governor_test COMMAND $<TARGET_FILE:fluid_tick_governor_test>)
set_tests_properties(fluid_tick_governor_test PROPERTIES LABELS "unit;fluids")

cubatarium_add_test(NAME fluid_fill_policy_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidFillPolicyTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

# Stage 5.4: fluid writes vs terrain residency and section retirement.
cubatarium_add_test(NAME fluid_terrain_guard_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/World/Physics/FluidUpdateSet.cpp
        src/Test/FluidTerrainGuardTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_kind_resolver_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidKindResolverTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_kind_preset_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Physics/FluidBlockResolver.cpp
        src/Test/FluidKindPresetTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME object_placement_mode_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/App/Platform/Log.cpp
        src/ResourcePacks/BlockNameUtil.cpp
        src/World/Objects/ObjectLibrary.cpp
        src/World/Objects/ObjectUtil.cpp
        src/Test/ObjectPlacementModeTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json glog::glog)

cubatarium_add_test(NAME fluid_permeable_decor_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/FluidUpdateSet.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidPermeableDecorTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_permeable_block_flag_test
    SOURCES
        src/Blocks/BlockDefinition.cpp
        src/Test/FluidPermeableBlockFlagTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_gameplay_fixes_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Objects/ObjectUtil.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/FluidUpdateSet.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidGameplayFixesTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME leaf_break_cascade_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Objects/ObjectUtil.cpp
        src/Test/LeafBreakCascadeTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME leaf_break_cascade_test
    COMMAND $<TARGET_FILE:leaf_break_cascade_test>)
set_tests_properties(leaf_break_cascade_test PROPERTIES LABELS "unit;blocks")

set(WORLDGEN_FLUID_CHUNK_TEST_SOURCES
    ${PHYSICS_MATERIAL_UNIT_SOURCES}
    src/Render/Mesh/ChunkMeshSnapshot.cpp
    src/Render/Mesh/GreedyMesher.cpp
    src/Render/Textures/TextureBase.cpp
    src/ResourcePacks/ResourcePack.cpp
    src/ResourcePacks/BlockNameUtil.cpp
    src/ResourcePacks/TextureOverrides.cpp
    src/ThirdParty/stb_image.cpp
    src/World/Chunks/ChunkGenerationToken.cpp
    src/World/Objects/ObjectLibrary.cpp
    src/World/Objects/ObjectUtil.cpp
    src/World/Physics/FluidSpreadSystem.cpp
    src/World/Physics/FluidFloodService.cpp
    src/World/Physics/FluidFillPolicy.cpp
    src/World/Physics/FluidTransformSim.cpp
    src/World/Physics/FluidBlockResolver.cpp
    src/World/Physics/LiquidDebugTrace.cpp
    src/WorldGen/Core/Noise.cpp
    src/WorldGen/Core/ProceduralSettings.cpp
    src/WorldGen/Core/WorldSeedParser.cpp
    src/WorldGen/Core/WorldGeneratorRegistry.cpp
    src/WorldGen/Core/WorldGenSets.cpp
    src/WorldGen/Core/WorldGenContext.cpp
    src/WorldGen/Core/WorldGenStageMask.cpp
    src/WorldGen/Core/WorldGenBlockResolver.cpp
    src/WorldGen/Core/BlockWorldColumnWriter.cpp
    src/WorldGen/Core/WorldGenRefs.cpp
    src/WorldGen/Core/WorldGenPack.cpp
    src/WorldGen/Core/WorldGenContentPin.cpp
    src/WorldGen/Core/WorldGenContentPinTls.cpp
    src/WorldGen/Core/IUWorldGenPipeline.cpp
    src/WorldGen/Stages/WorldGenStages.cpp
    src/WorldGen/Stages/MudflowErosion.cpp
    src/WorldGen/Stages/DensityTerrainFill.cpp
    src/WorldGen/Sampling/OverworldHeightSampler.cpp
    src/WorldGen/Sampling/ClimateSampler.cpp
    src/WorldGen/Sampling/TerrainClimateMapper.cpp
    src/WorldGen/Sampling/DensityRouter.cpp
    src/WorldGen/Sampling/DensityFieldSampler.cpp
    src/WorldGen/Sampling/AquiferSampler.cpp
    src/WorldGen/Pipelines/ComposableWorldGenerator.cpp
    src/WorldGen/Pipelines/WorldGenStageRunner.cpp
    src/WorldGen/Pipelines/ColumnGenerationService.cpp
    src/WorldGen/Sampling/BiomeSampler.cpp
    src/WorldGen/Sampling/BiomeRegistry.cpp
    src/WorldGen/Sampling/ColumnSample.cpp
    src/WorldGen/Sampling/CoarseHeightCache.cpp
    src/WorldGen/Features/CaveCarver.cpp
    src/WorldGen/Features/CaveDepthBand.cpp
    src/WorldGen/Features/RavineCarver.cpp
    src/WorldGen/Features/ValleyCarver.cpp
    src/WorldGen/Features/LakeCarver.cpp
    src/WorldGen/Features/OreVeinPlacer.cpp
    src/WorldGen/Features/ObjectFeatureConfig.cpp
    src/WorldGen/Features/ObjectPlacementConstraints.cpp
    src/WorldGen/Features/ObjectFeaturePlacer.cpp
    src/WorldGen/Features/BuiltinWorldGenFeatures.cpp
    src/WorldGen/Core/PipelineChunkPopulator.cpp
    src/WorldGen/Core/ProceduralWorldGenFactory.cpp
    src/App/Platform/Log.cpp
    src/App/Platform/WorkerJobKind.cpp)

cubatarium_add_test(NAME fluid_worldgen_chunk_test
    SOURCES
        ${WORLDGEN_FLUID_CHUNK_TEST_SOURCES}
        src/Test/FluidWorldGenChunkTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json glog::glog)
if(WIN32)
  target_link_libraries(fluid_worldgen_chunk_test dbghelp)
endif()
