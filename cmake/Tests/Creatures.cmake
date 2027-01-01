cubatarium_add_test(NAME navigation_pathfinder_test
    SOURCES
        src/Navigation/UNavigationPathfinder.cpp
        src/Navigation/UWaypointFollower.cpp
        src/Navigation/NavigationPathBudget.cpp
        src/Test/NavigationPathfinderTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME creature_activity_steering_test
    SOURCES
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Test/CreatureActivitySteeringTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_activity_steering_test
    COMMAND $<TARGET_FILE:creature_activity_steering_test>)
set_tests_properties(creature_activity_steering_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME locomotion_state_derive_test
    SOURCES
        src/Creatures/Locomotion/CreatureLocomotionFacts.cpp
        src/Test/LocomotionStateDeriveTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME creature_movement_diag_test
    SOURCES
        src/World/Diagnostics/CreatureMovementDiagnostics.cpp
        src/Test/CreatureMovementDiagTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME rider_carry_test
    SOURCES
        src/Test/RiderCarryTest.cpp
    LIBRARIES glm::glm)
add_test(NAME rider_carry_test COMMAND $<TARGET_FILE:rider_carry_test>)
set_tests_properties(rider_carry_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_reach_test
    SOURCES
        src/Test/CreatureReachTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_reach_test COMMAND $<TARGET_FILE:creature_reach_test>)
set_tests_properties(creature_reach_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_removal_queue_test
    SOURCES
        src/Test/CreatureRemovalQueueTest.cpp)
add_test(NAME creature_removal_queue_test COMMAND $<TARGET_FILE:creature_removal_queue_test>)
set_tests_properties(creature_removal_queue_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_gltf_clip_test
    SOURCES
        src/Creatures/Visual/Gltf/CreatureGltfAnimPlayer.cpp
        src/Creatures/Visual/Gltf/CreatureGltfBonePalette.cpp
        src/Test/CreatureGltfClipTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_gltf_clip_test COMMAND $<TARGET_FILE:creature_gltf_clip_test>)
set_tests_properties(creature_gltf_clip_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_light_cache_test
    SOURCES
        src/Test/CreatureLightCacheTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_light_cache_test COMMAND $<TARGET_FILE:creature_light_cache_test>)
set_tests_properties(creature_light_cache_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME item_model_cache_revision_test
    SOURCES
        src/Creatures/Core/CreatureInventory.cpp
        src/Test/ItemModelCacheRevisionTest.cpp
    LIBRARIES cubatarium_content cubatarium_audio glm::glm nlohmann_json::nlohmann_json)
add_test(NAME item_model_cache_revision_test COMMAND $<TARGET_FILE:item_model_cache_revision_test>)
set_tests_properties(item_model_cache_revision_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_tick_budget_test
    SOURCES
        src/Test/CreatureTickBudgetTest.cpp)
add_test(NAME creature_tick_budget_test COMMAND $<TARGET_FILE:creature_tick_budget_test>)
set_tests_properties(creature_tick_budget_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_habitat_test
    SOURCES
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Activity/Helpers/FlightPlanner.cpp
        src/Activity/Helpers/HabitatEscape.cpp
        src/Test/CreatureHabitatTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_habitat_test COMMAND $<TARGET_FILE:creature_habitat_test>)
set_tests_properties(creature_habitat_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_group_test
    SOURCES
        src/Activity/Agents/WanderActivityAgent.cpp
        src/Activity/Groups/CreatureGroupRegistry.cpp
        src/Activity/Groups/GroupMembership.cpp
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Activity/Helpers/FlightPlanner.cpp
        src/World/Diagnostics/CreatureMovementDiagnostics.cpp
        src/Test/CreatureGroupTest.cpp
    LIBRARIES cubatarium_content glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_group_test COMMAND $<TARGET_FILE:creature_group_test>)
set_tests_properties(creature_group_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_ecology_test
    SOURCES
        src/Activity/Ecology/BondActions.cpp
        src/Activity/Ecology/EcologyBrain.cpp
        src/Activity/Ecology/FeedingActions.cpp
        src/Activity/Ecology/FightingActions.cpp
        src/Activity/Groups/CreatureGroupRegistry.cpp
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Creatures/Ecology/ForageService.cpp
        src/Creatures/Ecology/PlantFood.cpp
        src/Test/CreatureEcologyTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_ecology_test COMMAND $<TARGET_FILE:creature_ecology_test>)
set_tests_properties(creature_ecology_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_think_policy_test
    SOURCES
        src/Test/CreatureThinkPolicyTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)
add_test(NAME creature_think_policy_test COMMAND $<TARGET_FILE:creature_think_policy_test>)
set_tests_properties(creature_think_policy_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME wander_interval_test
    SOURCES
        src/Activity/Agents/WanderActivityAgent.cpp
        src/Activity/Groups/CreatureGroupRegistry.cpp
        src/Activity/Groups/GroupMembership.cpp
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Activity/Helpers/FlightPlanner.cpp
        src/World/Diagnostics/CreatureMovementDiagnostics.cpp
        src/Test/WanderIntervalTest.cpp
    LIBRARIES cubatarium_content glm::glm nlohmann_json::nlohmann_json)
add_test(NAME wander_interval_test COMMAND $<TARGET_FILE:wander_interval_test>)
set_tests_properties(wander_interval_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME bot_player_activity_agent_test
    SOURCES
        src/Activity/Agents/BotPlayerActivityAgent.cpp
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Test/BotPlayerActivityAgentTest.cpp
    LIBRARIES glm::glm)
add_test(NAME bot_player_activity_agent_test COMMAND $<TARGET_FILE:bot_player_activity_agent_test>)
set_tests_properties(bot_player_activity_agent_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME multi_actor_parity_test
    SOURCES
        src/Creatures/Core/CreatureInventory.cpp
        src/Creatures/Visual/CreatureRigidModelLoader.cpp
        src/World/Interaction/WorldBlockStateStore.cpp
        src/Test/MultiActorParityTest.cpp
    LIBRARIES cubatarium_content cubatarium_audio glm::glm nlohmann_json::nlohmann_json)
add_test(NAME multi_actor_parity_test COMMAND $<TARGET_FILE:multi_actor_parity_test>)
set_tests_properties(multi_actor_parity_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_stats_test
    SOURCES
        src/Creatures/Visual/CreatureRigidModelLoader.cpp
        src/Test/CreatureStatsTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES cubatarium_content glm::glm nlohmann_json::nlohmann_json)
add_test(NAME creature_stats_test COMMAND $<TARGET_FILE:creature_stats_test>)
set_tests_properties(creature_stats_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME influence_hit_math_test
    SOURCES
        src/Creatures/Influence/InfluenceHitMath.cpp
        src/Test/InfluenceHitMathTest.cpp
    LIBRARIES cubatarium_content glm::glm)
add_test(NAME influence_hit_math_test COMMAND $<TARGET_FILE:influence_hit_math_test>)
set_tests_properties(influence_hit_math_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME tool_capabilities_test
    SOURCES
        src/Test/ToolCapabilitiesTest.cpp
    LIBRARIES cubatarium_content glm::glm)

cubatarium_add_test(NAME armor_equipment_test
    SOURCES
        src/Creatures/Core/CreatureInventory.cpp
        src/Test/ArmorEquipmentTest.cpp
    LIBRARIES cubatarium_content cubatarium_audio glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME item_render_asset_test
    SOURCES src/Items/ItemRenderAsset.cpp src/Items/ItemVisualState.cpp src/Items/ItemLabDiagnostics.cpp src/Test/ItemRenderAssetTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME item_render_asset_test COMMAND $<TARGET_FILE:item_render_asset_test>)
set_tests_properties(item_render_asset_test PROPERTIES LABELS "unit;items")

cubatarium_add_test(NAME fp_motion_controller_test
    SOURCES src/Items/FpMotionController.cpp src/Test/FpMotionControllerTest.cpp
    LIBRARIES cubatarium_content glm::glm)
add_test(NAME fp_motion_controller_test COMMAND $<TARGET_FILE:fp_motion_controller_test>)
set_tests_properties(fp_motion_controller_test PROPERTIES LABELS "unit;items")

cubatarium_add_test(NAME ownership_snapshot_test SOURCES src/Test/OwnershipSnapshotTest.cpp LIBRARIES nlohmann_json::nlohmann_json)
add_test(NAME ownership_snapshot_test COMMAND $<TARGET_FILE:ownership_snapshot_test>)
set_tests_properties(ownership_snapshot_test PROPERTIES LABELS "unit;items")

cubatarium_add_test(NAME throw_math_test SOURCES src/Test/ThrowMathTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME throw_math_test COMMAND $<TARGET_FILE:throw_math_test>)
set_tests_properties(throw_math_test PROPERTIES LABELS "unit;items")
cubatarium_add_test(NAME interaction_reach_test
    SOURCES src/Test/InteractionReachTest.cpp LIBRARIES glm::glm)
add_test(NAME interaction_reach_test COMMAND $<TARGET_FILE:interaction_reach_test>)
set_tests_properties(interaction_reach_test PROPERTIES LABELS "unit;blocks")
cubatarium_add_test(NAME player_controls_test
    SOURCES src/Test/PlayerControlsTest.cpp LIBRARIES glm::glm)
add_test(NAME player_controls_test COMMAND $<TARGET_FILE:player_controls_test>)
set_tests_properties(player_controls_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME inventory_transactions_test
    SOURCES
        src/Creatures/Core/CreatureInventory.cpp
        src/Test/InventoryTransactionsTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES cubatarium_content cubatarium_audio glm::glm nlohmann_json::nlohmann_json)
add_test(NAME inventory_transactions_test COMMAND $<TARGET_FILE:inventory_transactions_test>)
set_tests_properties(inventory_transactions_test PROPERTIES LABELS "unit;items")
target_compile_definitions(armor_equipment_test PRIVATE CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

cubatarium_add_test(NAME creature_skinned_draw_test
    SOURCES
        src/Creatures/Visual/CreatureBonePaletteGpu.cpp
        src/Test/CreatureSkinnedDrawTest.cpp
    LIBRARIES OpenGL::GL glm::glm GLEW::GLEW)

cubatarium_add_test(NAME creature_bone_skeleton_loader_test
    SOURCES
        src/Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonLoader.cpp
        src/Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.cpp
        src/Creatures/Visual/BoneSkeleton/BoneSkeletonHierarchy.cpp
        src/Test/CreatureBoneSkeletonLoaderTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

# Explicit research utility, not a test that can grant art/contact acceptance.
add_executable(creature_bone_motion_audit EXCLUDE_FROM_ALL
    tools/research/creature_bone_motion_audit.cpp
    src/Creatures/Visual/CreatureRigidModelLoader.cpp
    src/Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonLoader.cpp
    src/Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.cpp
    src/Creatures/Visual/BoneSkeleton/BoneSkeletonHierarchy.cpp
    src/Pose/BoneSkeleton/BoneSkeletonPoseEngine.cpp
    src/Pose/BoneSkeleton/SkeletalAnimationProfiles.cpp)
target_include_directories(creature_bone_motion_audit PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(creature_bone_motion_audit PRIVATE cubatarium_content glm::glm nlohmann_json::nlohmann_json)

add_executable(creature_gltf_render_envelope_audit EXCLUDE_FROM_ALL
    tools/research/creature_gltf_render_envelope_audit.cpp
    src/Creatures/Visual/Gltf/CreatureGltfLoader.cpp
    src/Creatures/Visual/Gltf/CreatureGltfBonePalette.cpp
    src/Creatures/Visual/Gltf/CreatureGltfAnimPlayer.cpp)
target_include_directories(creature_gltf_render_envelope_audit PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(creature_gltf_render_envelope_audit PRIVATE glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME creature_bone_ground_clearance_test
    SOURCES src/Test/CreatureBoneGroundClearanceTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_bone_ground_clearance_test COMMAND $<TARGET_FILE:creature_bone_ground_clearance_test>)
set_tests_properties(creature_bone_ground_clearance_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_gltf_transition_ground_clearance_test
    SOURCES src/Test/CreatureGltfTransitionGroundClearanceTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_gltf_transition_ground_clearance_test COMMAND $<TARGET_FILE:creature_gltf_transition_ground_clearance_test>)
set_tests_properties(creature_gltf_transition_ground_clearance_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_gltf_render_envelope_test
    SOURCES src/Test/CreatureGltfRenderEnvelopeTest.cpp
        src/Creatures/Visual/Gltf/CreatureGltfBonePalette.cpp
        src/Creatures/Visual/Gltf/CreatureGltfAnimPlayer.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_gltf_render_envelope_test COMMAND $<TARGET_FILE:creature_gltf_render_envelope_test>)
set_tests_properties(creature_gltf_render_envelope_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_draw_clip_bounds_test
    SOURCES src/Test/CreatureDrawClipBoundsTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_draw_clip_bounds_test COMMAND $<TARGET_FILE:creature_draw_clip_bounds_test>)
set_tests_properties(creature_draw_clip_bounds_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME known_air_terrain_slice_policy_test
    SOURCES src/Test/KnownAirTerrainSlicePolicyTest.cpp)
add_test(NAME known_air_terrain_slice_policy_test COMMAND $<TARGET_FILE:known_air_terrain_slice_policy_test>)
set_tests_properties(known_air_terrain_slice_policy_test PROPERTIES LABELS "unit;creatures;streaming")

cubatarium_add_test(NAME creature_equipment_fit_test
    SOURCES src/Test/CreatureEquipmentFitTest.cpp
    LIBRARIES glm::glm)
add_test(NAME creature_equipment_fit_test COMMAND $<TARGET_FILE:creature_equipment_fit_test>)
set_tests_properties(creature_equipment_fit_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME creature_gltf_loader_test
    SOURCES
        src/Creatures/Visual/Gltf/CreatureGltfLoader.cpp
        src/Creatures/Visual/Gltf/CreatureGltfAnimPlayer.cpp
        src/Creatures/Visual/Gltf/CreatureGltfBonePalette.cpp
        src/Test/CreatureGltfLoaderTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME human_atlas_compositor_test
    SOURCES
        src/Core/Memory/StbiImageCodec.cpp
        src/Creatures/Visual/HumanAtlasCompositor.cpp
        src/Test/HumanAtlasCompositorTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES cubatarium_content nlohmann_json::nlohmann_json)
add_test(NAME human_atlas_compositor_test COMMAND $<TARGET_FILE:human_atlas_compositor_test>)
set_tests_properties(human_atlas_compositor_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME faction_system_test
    SOURCES
        src/Creatures/Factions/FactionSystem.cpp
        src/Test/FactionSystemTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME faction_system_test COMMAND $<TARGET_FILE:faction_system_test>)
set_tests_properties(faction_system_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME npc_role_activity_agent_test
    SOURCES
        src/Activity/Agents/NpcRoleActivityAgent.cpp
        src/Activity/Npc/NpcTasks.cpp
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Test/NpcRoleActivityAgentTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME npc_role_activity_agent_test COMMAND $<TARGET_FILE:npc_role_activity_agent_test>)
set_tests_properties(npc_role_activity_agent_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME world_block_state_store_test
    SOURCES
        src/World/Interaction/WorldBlockStateStore.cpp
        src/Creatures/Core/CreatureInventory.cpp
        src/Test/WorldBlockStateStoreTest.cpp
    LIBRARIES cubatarium_content cubatarium_audio glm::glm nlohmann_json::nlohmann_json)
add_test(NAME world_block_state_store_test COMMAND $<TARGET_FILE:world_block_state_store_test>)
set_tests_properties(world_block_state_store_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME world_poi_and_dormant_test
    SOURCES
        src/World/Poi/WorldPoiRegistry.cpp
        src/World/Poi/ChunkDormantBotStore.cpp
        src/Test/WorldPoiAndDormantTest.cpp
    LIBRARIES cubatarium_content glm::glm nlohmann_json::nlohmann_json)
add_test(NAME world_poi_and_dormant_test COMMAND $<TARGET_FILE:world_poi_and_dormant_test>)
set_tests_properties(world_poi_and_dormant_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME trade_and_fishing_service_test
    SOURCES
        src/Game/Economy/TradeService.cpp
        src/Game/Fishing/FishingService.cpp
        src/Creatures/Core/CreatureInventory.cpp
        src/Test/TradeAndFishingServiceTest.cpp
    LIBRARIES cubatarium_content cubatarium_audio glm::glm nlohmann_json::nlohmann_json)
add_test(NAME trade_and_fishing_service_test COMMAND $<TARGET_FILE:trade_and_fishing_service_test>)
set_tests_properties(trade_and_fishing_service_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME npc_all_roles_and_village_test
    SOURCES
        src/Activity/Agents/NpcRoleActivityAgent.cpp
        src/Activity/Npc/NpcTasks.cpp
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Test/NpcAllRolesAndVillageTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME npc_all_roles_and_village_test COMMAND $<TARGET_FILE:npc_all_roles_and_village_test>)
set_tests_properties(npc_all_roles_and_village_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME bot_performance_and_save_qa_test
    SOURCES
        src/Activity/Agents/NpcRoleActivityAgent.cpp
        src/Activity/Npc/NpcTasks.cpp
        src/Activity/Helpers/CreatureActivitySteering.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/Creatures/Core/CreatureInventory.cpp
        src/Creatures/Factions/FactionSystem.cpp
        src/Creatures/Visual/HumanAtlasCompositor.cpp
        src/Navigation/NavigationPathBudget.cpp
        src/World/Interaction/WorldBlockStateStore.cpp
        src/World/Poi/WorldPoiRegistry.cpp
        src/World/Poi/ChunkDormantBotStore.cpp
        src/Test/BotPerformanceAndSaveQaTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES cubatarium_content cubatarium_audio glm::glm nlohmann_json::nlohmann_json)
add_test(NAME bot_performance_and_save_qa_test COMMAND $<TARGET_FILE:bot_performance_and_save_qa_test>)
set_tests_properties(bot_performance_and_save_qa_test PROPERTIES LABELS "unit;creatures")

cubatarium_add_test(NAME appearance_texture_cache_test
    SOURCES
        src/Core/Memory/StbiImageCodec.cpp
        src/Creatures/Visual/HumanAtlasCompositor.cpp
        src/Creatures/Visual/AppearanceTextureCache.cpp
        src/Test/AppearanceTextureCacheTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES cubatarium_content OpenGL::GL GLEW::GLEW glfw glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_compile_definitions(appearance_texture_cache_test PRIVATE GLEW_STATIC)
endif()
add_test(NAME appearance_texture_cache_test COMMAND $<TARGET_FILE:appearance_texture_cache_test>)
set_tests_properties(appearance_texture_cache_test PROPERTIES LABELS "unit;creatures;gpu" SKIP_RETURN_CODE 77 TIMEOUT 30)
