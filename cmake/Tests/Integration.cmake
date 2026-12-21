cubatarium_add_test(NAME physics_integration_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/Test/PhysicsIntegrationTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME physics_profile_hash_test
    SOURCES
        ${PHYSICS_REPLAY_TEST_SOURCES}
        src/Test/PhysicsProfileHashTest.cpp
    LIBRARIES glm::glm)

set(PHYSICS_UWORLD_TEST_SOURCES
    ${PHYSICS_REGISTRY_TEST_SOURCES}
    ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
    src/World/Collision/WorldCollision.cpp
    src/World/Collision/VoxelDdaTraversal.cpp
    src/World/Physics/MaterialReactionRules.cpp
    src/World/Physics/MaterialReactionRulesRegistry.cpp
    src/World/Physics/CollisionReadiness.cpp
    src/World/Physics/PhysicsChunkDistance.cpp
    src/World/Physics/PhysicsQueuePurge.cpp
    src/World/Physics/PhysicsProfileFactory.cpp
    src/World/Physics/PrimitivePhysicsProfile.cpp
    src/World/Physics/StandardPhysicsProfile.cpp
    src/World/Physics/AdvancedPhysicsProfile.cpp
    src/World/Physics/WorldMovementPhysicsService.cpp
    src/World/Physics/WorldBlockPhysicsService.cpp
    src/World/Physics/WorldChunkDirtyService.cpp
    src/World/Physics/BlockUpdateQueue.cpp
    src/World/Physics/FluidUpdateSet.cpp
    src/World/Physics/ChunkRebuildQueue.cpp
    src/World/Physics/FallingBlockRules.cpp
    src/World/Physics/FallingBlockRulesRegistry.cpp
    src/World/Physics/FallingBlocksSystem.cpp
    ${PHYSICS_FLUID_SIM_SOURCES}
    src/World/Physics/ChunkPhysicsSeed.cpp
    src/Render/Primitives/Cube.cpp
    src/Creatures/Core/CreatureBounds.cpp
    src/World/Raycast/BlockRaycast.cpp
    src/World/Core/World.cpp
    src/World/Core/WorldViewBinding.cpp
    src/World/Diagnostics/CreatureTickTrace.cpp
    src/World/Environment/WorldEnvironment.cpp
    src/World/Mesh/WorldMeshService.cpp
    src/World/Streaming/WorldStreaming.cpp
    src/World/Streaming/DirectTerrainWorldSource.cpp
    src/World/Streaming/MemoryBudgetController.cpp
    src/World/Streaming/ChunkEmergeCoordinator.cpp
    src/World/Streaming/ColumnFlowScheduler.cpp
    src/World/Streaming/ColumnFlowExecutor.cpp
    src/World/Streaming/ColumnRecordCoordinator.cpp
    src/World/Streaming/EnterVisualGate.cpp
    src/World/Lighting/CpuLightingSeedBackend.cpp
    src/World/Lighting/GpuLightingSeedBackend.cpp
    src/World/Lighting/LightingSeedBackendFactory.cpp
    src/World/Persistence/WorldPersistence.cpp
    src/World/Core/WorldCooperativeOps.cpp
    src/World/Diagnostics/MovementDiagnosticsRecorder.cpp)

cubatarium_add_test(NAME collision_broadphase_subchunk_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/WorldCollisionCreatureStubs.cpp
        src/Test/CollisionBroadphaseSubchunkTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME collision_broadphase_subchunk_test
    COMMAND $<TARGET_FILE:collision_broadphase_subchunk_test>)
set_tests_properties(collision_broadphase_subchunk_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME fluid_placement_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/FluidPlacementTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME fluid_placement_test COMMAND $<TARGET_FILE:fluid_placement_test>)
set_tests_properties(fluid_placement_test PROPERTIES LABELS "unit;blocks")

cubatarium_add_test(NAME block_placement_raycast_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/WorldCollisionCreatureStubs.cpp
        src/Test/BlockPlacementRaycastTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME block_placement_raycast_test
    COMMAND $<TARGET_FILE:block_placement_raycast_test>)
set_tests_properties(block_placement_raycast_test PROPERTIES LABELS "unit;blocks")

cubatarium_add_test(NAME block_raycast_target_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/BlockRaycastTargetTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME block_raycast_target_test
    COMMAND $<TARGET_FILE:block_raycast_target_test>)
set_tests_properties(block_raycast_target_test PROPERTIES LABELS "unit;blocks")

cubatarium_add_test(NAME material_reaction_rules_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Test/MaterialReactionRulesTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME movement_integration_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/MovementIntegrationTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME movement_integration_test
    COMMAND $<TARGET_FILE:movement_integration_test>)
set_tests_properties(movement_integration_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME player_clearance_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/PlayerClearanceTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME player_clearance_test COMMAND $<TARGET_FILE:player_clearance_test>)
set_tests_properties(player_clearance_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_terrestrial_gate_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/CreatureTerrestrialGateTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_terrestrial_gate_test
    COMMAND $<TARGET_FILE:creature_terrestrial_gate_test>)
set_tests_properties(creature_terrestrial_gate_test PROPERTIES LABELS "unit;creatures")
