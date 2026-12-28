cubatarium_add_test(NAME physics_integration_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/Test/PhysicsIntegrationTest.cpp
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME physics_profile_hash_test
    SOURCES
        ${PHYSICS_REPLAY_TEST_SOURCES}
        src/Test/PhysicsProfileHashTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME collision_broadphase_subchunk_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/WorldCollisionCreatureStubs.cpp
        src/Test/CollisionBroadphaseSubchunkTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)
add_test(NAME collision_broadphase_subchunk_test
    COMMAND $<TARGET_FILE:collision_broadphase_subchunk_test>)
set_tests_properties(collision_broadphase_subchunk_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME fluid_placement_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/FluidPlacementTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)
add_test(NAME fluid_placement_test COMMAND $<TARGET_FILE:fluid_placement_test>)
set_tests_properties(fluid_placement_test PROPERTIES LABELS "unit;blocks")

cubatarium_add_test(NAME block_placement_raycast_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/WorldCollisionCreatureStubs.cpp
        src/Test/BlockPlacementRaycastTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)
add_test(NAME block_placement_raycast_test
    COMMAND $<TARGET_FILE:block_placement_raycast_test>)
set_tests_properties(block_placement_raycast_test PROPERTIES LABELS "unit;blocks")

cubatarium_add_test(NAME block_raycast_target_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/BlockRaycastTargetTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)
add_test(NAME block_raycast_target_test
    COMMAND $<TARGET_FILE:block_raycast_target_test>)
set_tests_properties(block_raycast_target_test PROPERTIES LABELS "unit;blocks")

cubatarium_add_test(NAME material_reaction_rules_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Test/MaterialReactionRulesTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME movement_integration_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/MovementIntegrationTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)
add_test(NAME movement_integration_test
    COMMAND $<TARGET_FILE:movement_integration_test>)
set_tests_properties(movement_integration_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME player_clearance_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/PlayerClearanceTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)
add_test(NAME player_clearance_test COMMAND $<TARGET_FILE:player_clearance_test>)
set_tests_properties(player_clearance_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_terrestrial_gate_test
    SOURCES
        ${PHYSICS_COLLISION_UNIT_SOURCES}
        src/Test/CreatureTerrestrialGateTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_world_data glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_terrestrial_gate_test
    COMMAND $<TARGET_FILE:creature_terrestrial_gate_test>)
set_tests_properties(creature_terrestrial_gate_test PROPERTIES LABELS "unit;creatures")
