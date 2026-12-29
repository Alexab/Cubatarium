set(PHYSICS_BLOCKWORLD_TEST_SOURCES)

cubatarium_add_test(NAME capture_worker_integration_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Mesh/Contracts/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureWorker.cpp
        src/Test/CaptureWorkerIntegrationTest.cpp
    DEFINITIONS CUBATARIUM_CAPTURE_WORKER_FIXTURE=1
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME capture_incremental_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Mesh/Contracts/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureStore.cpp
        src/Test/CaptureIncrementalTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME capture_token_validation_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Mesh/Contracts/ChunkMeshSnapshot.cpp
        src/Render/Mesh/MeshCaptureStore.cpp
        src/Render/Mesh/MeshCaptureWorker.cpp
        src/Test/CaptureTokenValidationTest.cpp
    DEFINITIONS CUBATARIUM_CAPTURE_WORKER_FIXTURE=1
    LIBRARIES cubatarium_world_data glm::glm)

set(PHYSICS_FLUID_SIM_SOURCES
    src/World/Physics/FluidSpreadSystem.cpp)

set(PHYSICS_LIGHT_REGISTRY_DEF CUTUM_PHYSICS_LIGHT_REGISTRY)

set(PHYSICS_COLLISION_UNIT_SOURCES
    ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
    src/Blocks/BlockRegistry.cpp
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
    src/World/Physics/MaterialReactionRules.cpp
    src/World/Physics/MaterialReactionRulesRegistry.cpp)

cubatarium_add_test(NAME block_update_queue_purge_test
    SOURCES
        src/World/Physics/BlockUpdateQueue.cpp
        src/World/Physics/PhysicsChunkDistance.cpp
        src/World/Physics/PhysicsQueuePurge.cpp
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/BlockUpdateQueuePurgeTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME liquid_queue_priority_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/LiquidQueuePriorityTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME chunk_rebuild_queue_test
    SOURCES
        src/World/Physics/ChunkRebuildQueue.cpp
        src/World/Physics/PhysicsChunkDistance.cpp
        src/World/Physics/PhysicsQueuePurge.cpp
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/ChunkRebuildQueueTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME block_update_queue_order_test
    SOURCES
        src/World/Physics/BlockUpdateQueue.cpp
        src/World/Physics/PhysicsChunkDistance.cpp
        src/World/Physics/PhysicsQueuePurge.cpp
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/BlockUpdateQueueOrderTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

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
        src/Core/Platform/IUPlatformPaths.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/Core/Memory/StbiPngEncoder.cpp
        src/Gui/Cache/InventoryIconService.cpp
        src/Test/InventoryIconFingerprintTest.cpp
    LIBRARIES OpenGL::GL GLEW::GLEW nlohmann_json::nlohmann_json glm::glm)

set(PHYSICS_REPLAY_TEST_SOURCES
    src/World/Physics/BlockUpdateQueue.cpp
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
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME physics_budget_guard_test
    SOURCES
        ${PHYSICS_REPLAY_TEST_SOURCES}
        src/Test/PhysicsBudgetGuardTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME liquid_queue_backpressure_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/LiquidQueueBackpressureTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME collision_readiness_gate_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/World/Physics/CollisionReadiness.cpp
        src/Test/CollisionReadinessGateTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME movement_chunk_boundary_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/MovementChunkBoundaryTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME falling_blocks_stability_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Physics/FallingBlockRules.cpp
        src/World/Physics/Replay/WorldStateHasher.cpp
        src/Test/FallingBlocksStabilityTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

set(PHYSICS_REGISTRY_TEST_SOURCES
    src/Blocks/BlockRegistry.cpp
    src/Render/Textures/TextureBase.cpp
    src/Render/Textures/TextureCube.cpp
    src/Render/Textures/BlockTextureLookup.cpp)

cubatarium_add_test(NAME fluid_state_pack_test
    SOURCES
        src/Test/FluidStatePackTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME world_view_settings_test
    SOURCES
        src/Test/WorldViewSettingsTest.cpp
        src/World/View/WorldViewSettings.cpp
    LIBRARIES nlohmann_json::nlohmann_json)
