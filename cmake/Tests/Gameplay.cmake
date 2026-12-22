cubatarium_add_test(NAME view_ray_math_test
    SOURCES
        src/Test/ViewRayMathTest.cpp
        src/World/View/ViewRayMath.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME environment_config_celestial_test
    SOURCES
        src/Test/EnvironmentConfigCelestialTest.cpp
        src/World/Environment/EnvironmentConfig.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME weather_front_field_test
    SOURCES
        src/Test/WeatherFrontFieldTest.cpp
        src/World/Environment/WeatherField.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME chunk_light_pack_test
    SOURCES
        src/Test/ChunkLightPackTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME block_light_emission_parse_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Blocks/BlockDefinition.cpp
        src/Blocks/BlockDefinitionStorage.cpp
        src/Test/BlockLightEmissionParseTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME block_hardness_parse_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Blocks/BlockDefinition.cpp
        src/Blocks/BlockDefinitionStorage.cpp
        src/Test/BlockHardnessParseTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME block_break_duration_test
    SOURCES
        src/Test/BlockBreakDurationTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME inventory_mode_test
    SOURCES
        src/Creatures/Core/CreatureInventory.cpp
        src/Items/ItemDefinitionStorage.cpp
        src/Items/ItemVisualPresetLibrary.cpp
        src/Items/ToolCapabilities.cpp
        src/Test/InventoryModeTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME influence_use_test
    SOURCES
        src/Items/ItemUseRegistry.cpp
        src/Test/InfluenceUseTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME recipe_registry_test
    SOURCES
        src/Creatures/Core/CreatureInventory.cpp
        src/Items/ItemDefinitionStorage.cpp
        src/Items/ItemVisualPresetLibrary.cpp
        src/Items/ToolCapabilities.cpp
        src/Game/Crafting/RecipeRegistry.cpp
        src/Test/RecipeRegistryTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME resource_economy_test
    SOURCES
        src/Creatures/Core/CreatureInventory.cpp
        src/Items/ItemDefinitionStorage.cpp
        src/Items/ItemVisualPresetLibrary.cpp
        src/Items/ToolCapabilities.cpp
        src/Game/Economy/ResourceEconomy.cpp
        src/Test/ResourceEconomyTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

target_compile_definitions(resource_economy_test PRIVATE CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

cubatarium_add_test(NAME item_survival_hooks_test
    SOURCES
        src/Creatures/Core/CreatureCatalogTypes.cpp
        src/Creatures/Core/CreatureInventory.cpp
        src/Creatures/Definition/CreatureDefinitionStorage.cpp
        src/Creatures/Locomotion/LocomotionTypes.cpp
        src/Creatures/Stats/CreatureStatsDefaults.cpp
        src/Creatures/Stats/CreatureStatsJson.cpp
        src/Creatures/Visual/CreatureRigidModelLoader.cpp
        src/Game/Economy/ResourceEconomy.cpp
        src/Items/ItemDefinitionStorage.cpp
        src/Items/ItemUseRegistry.cpp
        src/Items/ItemVisualPresetLibrary.cpp
        src/Items/ToolCapabilities.cpp
        src/Test/ItemSurvivalHooksTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME item_survival_hooks_test COMMAND $<TARGET_FILE:item_survival_hooks_test>)
set_tests_properties(item_survival_hooks_test PROPERTIES LABELS "unit;items")

cubatarium_add_test(NAME mode_policy_test
    SOURCES
        src/Test/ModePolicyTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME mode_policy_test COMMAND $<TARGET_FILE:mode_policy_test>)
set_tests_properties(mode_policy_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_spawn_selection_test
    SOURCES
        src/Test/CreatureSpawnSelectionTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_spawn_selection_test
    COMMAND $<TARGET_FILE:creature_spawn_selection_test>)
set_tests_properties(creature_spawn_selection_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME natural_spawn_rules_test
    SOURCES
        src/Test/NaturalSpawnRulesTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME natural_spawn_rules_test
    COMMAND $<TARGET_FILE:natural_spawn_rules_test>)
set_tests_properties(natural_spawn_rules_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_spatial_index_test
    SOURCES
        src/World/Environment/CreatureSpatialIndex.cpp
        src/World/Math/GridMath.cpp
        src/Test/CreatureSpatialIndexTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_spatial_index_test
    COMMAND $<TARGET_FILE:creature_spatial_index_test>)
set_tests_properties(creature_spatial_index_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_visual_backend_select_test
    SOURCES
        src/Creatures/Core/CreatureCatalogTypes.cpp
        src/Creatures/Visual/CreatureVisualBackendSelect.cpp
        src/Test/CreatureVisualBackendSelectTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_visual_backend_select_test
    COMMAND $<TARGET_FILE:creature_visual_backend_select_test>)
set_tests_properties(creature_visual_backend_select_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_appearance_test
    SOURCES
        src/Creatures/Stats/CreatureStatsDefaults.cpp
        src/Creatures/Stats/CreatureStatsJson.cpp
        src/Creatures/Locomotion/LocomotionTypes.cpp
        src/Creatures/Core/CreatureCatalogTypes.cpp
        src/Creatures/Definition/CreatureDefinitionStorage.cpp
        src/Creatures/Definition/SkinDefinitionStorage.cpp
        src/Creatures/Visual/CreatureRigidModelLoader.cpp
        src/Creatures/Visual/CreatureAppearance.cpp
        src/Test/CreatureAppearanceTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_appearance_test
    COMMAND $<TARGET_FILE:creature_appearance_test>)
set_tests_properties(creature_appearance_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME progress_snapshot_test
    SOURCES
        src/Core/Progress/LatestProgressSink.cpp
        src/Test/ProgressSnapshotTest.cpp
    LIBRARIES glm::glm)
add_test(NAME progress_snapshot_test
    COMMAND $<TARGET_FILE:progress_snapshot_test>)
set_tests_properties(progress_snapshot_test PROPERTIES LABELS "unit;gui")

cubatarium_add_test(NAME creature_model_integrity_test
    SOURCES
        src/Creatures/Stats/CreatureStatsDefaults.cpp
        src/Creatures/Stats/CreatureStatsJson.cpp
        src/Creatures/Locomotion/LocomotionTypes.cpp
        src/Creatures/Core/CreatureCatalogTypes.cpp
        src/Creatures/Definition/CreatureDefinitionStorage.cpp
        src/Creatures/Visual/CreatureRigidModelLoader.cpp
        src/Creatures/Visual/CreatureVisualBackendSelect.cpp
        src/Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.cpp
        src/Creatures/Visual/BoneSkeleton/BoneSkeletonHierarchy.cpp
        src/Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonLoader.cpp
        src/Creatures/Visual/Gltf/CreatureGltfLoader.cpp
        src/Pose/BoneSkeleton/BoneSkeletonPoseEngine.cpp
        src/Pose/BoneSkeleton/SkeletalAnimationProfiles.cpp
        src/Test/CreatureModelIntegrityTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_model_integrity_test
    COMMAND $<TARGET_FILE:creature_model_integrity_test>)
set_tests_properties(creature_model_integrity_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_shader_parity_test
    SOURCES
        src/Test/CreatureShaderParityTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME creature_shader_parity_test
    COMMAND $<TARGET_FILE:creature_shader_parity_test>)
set_tests_properties(creature_shader_parity_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_aquatic_spawn_test
    SOURCES
        src/Test/CreatureAquaticSpawnTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES glm::glm)
add_test(NAME creature_aquatic_spawn_test
    COMMAND $<TARGET_FILE:creature_aquatic_spawn_test>)
set_tests_properties(creature_aquatic_spawn_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_spawn_zones_test
    SOURCES
        src/Creatures/Core/CreatureCatalogTypes.cpp
        src/WorldGen/Sampling/BiomeRegistry.cpp
        src/Test/CreatureSpawnZonesTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_spawn_zones_test
    COMMAND $<TARGET_FILE:creature_spawn_zones_test>)
set_tests_properties(creature_spawn_zones_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME environment_light_test
    SOURCES
        src/Test/EnvironmentLightTest.cpp
    LIBRARIES glm::glm)
add_test(NAME environment_light_test
    COMMAND $<TARGET_FILE:environment_light_test>)
set_tests_properties(environment_light_test PROPERTIES LABELS "unit;creatures")

# Collision boxes must match the visible glTF model (see tools/creature_bounds_audit.py).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  foreach(engine_tool_test IN ITEMS engine_smoke_verdict engine_smoke_run)
    add_test(NAME ${engine_tool_test}_test
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/test_${engine_tool_test}.py"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(${engine_tool_test}_test PROPERTIES LABELS "unit;streaming")
  endforeach()
  add_test(NAME creature_bounds_audit_test
      COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/creature_bounds_audit.py" --check
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  set_tests_properties(creature_bounds_audit_test PROPERTIES LABELS "unit;creatures")
endif()

cubatarium_add_test(NAME creature_influence_channels_test
    SOURCES
        src/Creatures/Influence/InfluenceHitMath.cpp
        src/Items/ToolCapabilities.cpp
        src/Test/CreatureInfluenceChannelsTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_influence_channels_test
    COMMAND $<TARGET_FILE:creature_influence_channels_test>)
set_tests_properties(creature_influence_channels_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_spawn_planner_test
    SOURCES
        src/Creatures/Definition/CreatureDefinitionStorage.cpp
        src/Creatures/Stats/CreatureStatsDefaults.cpp
        src/Creatures/Stats/CreatureStatsJson.cpp
        src/Creatures/Locomotion/LocomotionTypes.cpp
        src/Creatures/Core/CreatureCatalogTypes.cpp
        src/Creatures/Visual/CreatureRigidModelLoader.cpp
        src/Creatures/Spawning/UCreatureSpawnPlanner.cpp
        src/Test/CreatureSpawnPlannerTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_spawn_planner_test
    COMMAND $<TARGET_FILE:creature_spawn_planner_test>)
set_tests_properties(creature_spawn_planner_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_draw_queue_test
    SOURCES
        src/Creatures/Visual/CreatureDrawQueue.cpp
        src/Test/CreatureDrawQueueTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_draw_queue_test
    COMMAND $<TARGET_FILE:creature_draw_queue_test>)
set_tests_properties(creature_draw_queue_test PROPERTIES LABELS "unit;creatures")
