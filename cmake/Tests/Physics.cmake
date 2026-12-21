set(PHYSICS_BLOCKWORLD_TEST_SOURCES
    src/World/Core/BlockWorld.cpp
    src/World/Core/IUBlockWriter.cpp
    src/World/Chunks/ChunkManager.cpp
    src/World/Chunks/Chunk.cpp
    src/World/Chunks/ChunkBuffer.cpp
    src/World/Math/GridMath.cpp
    src/World/Math/FluidCellState.cpp
    src/Blocks/BlockDefinitionStorage.cpp
    src/Blocks/BlockDefinition.cpp)

cubatarium_add_test(NAME capture_worker_integration_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Core/Jobs/JobThreadPool.cpp
        src/App/Platform/WorkerJobKind.cpp
        src/Core/Jobs/JobThreadBudget.cpp
        src/Core/Jobs/PipelineAdmission.cpp
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureWorker.cpp
        src/Test/CaptureWorkerIntegrationTest.cpp
    DEFINITIONS CUBATARIUM_CAPTURE_WORKER_FIXTURE=1
    LIBRARIES glm::glm)

cubatarium_add_test(NAME capture_incremental_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Core/Jobs/PipelineAdmission.cpp
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureStore.cpp
        src/Test/CaptureIncrementalTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME capture_token_validation_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Core/Jobs/JobThreadPool.cpp
        src/App/Platform/WorkerJobKind.cpp
        src/Core/Jobs/JobThreadBudget.cpp
        src/Core/Jobs/PipelineAdmission.cpp
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureStore.cpp
        src/Render/Mesh/MeshCaptureWorker.cpp
        src/Test/CaptureTokenValidationTest.cpp
    DEFINITIONS CUBATARIUM_CAPTURE_WORKER_FIXTURE=1
    LIBRARIES glm::glm)

set(PHYSICS_FLUID_SIM_SOURCES
    src/World/Core/RuntimeTuning.cpp
    src/World/Physics/FluidSpreadSystem.cpp
    src/World/Physics/FluidFloodService.cpp
    src/World/Physics/FluidFillPolicy.cpp
    src/World/Physics/FluidTransformSim.cpp
    src/World/Physics/FluidBlockResolver.cpp
    src/World/Physics/LiquidDebugTrace.cpp)

set(PHYSICS_LIGHT_REGISTRY_DEF CUTUM_PHYSICS_LIGHT_REGISTRY)

set(PHYSICS_COLLISION_UNIT_SOURCES
    ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
    src/Blocks/BlockRegistry.cpp
    src/World/Core/RuntimeTuning.cpp
    src/World/Core/FluidColumnSurfaceQuery.cpp
    src/World/Physics/MaterialReactionRulesRegistry.cpp
    src/World/Collision/WorldCollision.cpp
    src/World/Collision/VoxelDdaTraversal.cpp
    src/World/Physics/CollisionReadiness.cpp
    src/World/Raycast/BlockRaycast.cpp
    src/Creatures/Core/CreatureBounds.cpp
    src/Render/Primitives/Cube.cpp)

set(PHYSICS_MATERIAL_UNIT_SOURCES
    ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
    src/Blocks/BlockRegistry.cpp
    src/World/Core/RuntimeTuning.cpp
    src/World/Physics/MaterialReactionRules.cpp
    src/World/Physics/MaterialReactionRulesRegistry.cpp)

cubatarium_add_test(NAME block_update_queue_purge_test
    SOURCES
        src/World/Physics/BlockUpdateQueue.cpp
        src/World/Physics/PhysicsChunkDistance.cpp
        src/World/Physics/PhysicsQueuePurge.cpp
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/BlockUpdateQueuePurgeTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME liquid_queue_priority_test
    SOURCES
        src/World/Physics/FluidUpdateSet.cpp
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/LiquidQueuePriorityTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME chunk_rebuild_queue_test
    SOURCES
        src/World/Physics/ChunkRebuildQueue.cpp
        src/World/Physics/PhysicsChunkDistance.cpp
        src/World/Physics/PhysicsQueuePurge.cpp
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/ChunkRebuildQueueTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME block_update_queue_order_test
    SOURCES
        src/World/Physics/BlockUpdateQueue.cpp
        src/World/Physics/PhysicsChunkDistance.cpp
        src/World/Physics/PhysicsQueuePurge.cpp
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/BlockUpdateQueueOrderTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME voxel_dda_traversal_test
    SOURCES
        src/World/Collision/VoxelDdaTraversal.cpp
        src/Test/VoxelDdaTraversalTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME physics_profile_parse_test
    SOURCES
        src/Test/PhysicsProfileParseTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME inventory_icon_fingerprint_test
    SOURCES
        src/App/Platform/IUPlatformPaths.cpp
        src/ThirdParty/stb_image.cpp
        src/ThirdParty/stb_image_write.cpp
        src/Gui/Cache/InventoryIconService.cpp
        src/Test/InventoryIconFingerprintTest.cpp
    LIBRARIES OpenGL::GL GLEW::GLEW nlohmann_json::nlohmann_json glm::glm)

set(PHYSICS_REPLAY_TEST_SOURCES
    src/World/Physics/BlockUpdateQueue.cpp
    src/World/Physics/FluidUpdateSet.cpp
    src/World/Physics/ChunkRebuildQueue.cpp
    src/World/Physics/PhysicsChunkDistance.cpp
    src/World/Physics/PhysicsQueuePurge.cpp
    src/World/Physics/Replay/ReplayInputLog.cpp
    src/World/Physics/Replay/ReplayWorldFixture.cpp
    src/World/Physics/Replay/WorldStateHasher.cpp
    ${PHYSICS_BLOCKWORLD_TEST_SOURCES})

cubatarium_add_test(NAME deterministic_replay_test
    SOURCES
        ${PHYSICS_REPLAY_TEST_SOURCES}
        src/Test/DeterministicReplayTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME physics_budget_guard_test
    SOURCES
        ${PHYSICS_REPLAY_TEST_SOURCES}
        src/Test/PhysicsBudgetGuardTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME liquid_queue_backpressure_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Physics/FluidUpdateSet.cpp
        src/Test/LiquidQueueBackpressureTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME collision_readiness_gate_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Physics/CollisionReadiness.cpp
        src/Test/CollisionReadinessGateTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME movement_chunk_boundary_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/MovementChunkBoundaryTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME falling_blocks_stability_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FallingBlockRules.cpp
        src/World/Physics/Replay/WorldStateHasher.cpp
        src/Test/FallingBlocksStabilityTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

set(PHYSICS_REGISTRY_TEST_SOURCES
    src/Blocks/BlockRegistry.cpp
    src/Render/Textures/TextureBase.cpp
    src/Render/Textures/TextureCube.cpp)

cubatarium_add_test(NAME fluid_state_pack_test
    SOURCES
        src/Test/FluidStatePackTest.cpp
        src/World/Math/FluidCellState.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME world_view_settings_test
    SOURCES
        src/Test/WorldViewSettingsTest.cpp
        src/World/View/WorldViewSettings.cpp
    LIBRARIES nlohmann_json::nlohmann_json)
