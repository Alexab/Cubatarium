cubatarium_add_test(NAME chunk_lighting_propagation_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Lighting/LightUtil.cpp
        src/World/Lighting/ChunkLighting.cpp
        src/World/Lighting/FullLightingPipeline.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/Test/GpuBlocklightFloodHostStub.cpp
        src/Test/GpuSkylightSeedHostStub.cpp
        src/Test/ChunkLightingPropagationTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

foreach(_sync_light_mode sync-noop sync-neighbor sync-halo unknown-boundary sparse-sky sync-parity edit-contract edit-memory six-faces)
  add_test(NAME light_${_sync_light_mode}_test
      COMMAND $<TARGET_FILE:chunk_lighting_propagation_test> --${_sync_light_mode})
  set_tests_properties(light_${_sync_light_mode}_test PROPERTIES LABELS "unit;lighting;streaming")
endforeach()

cubatarium_add_test(NAME chunk_bulk_blocklight_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Lighting/LightUtil.cpp
        src/World/Lighting/ChunkLighting.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/Test/GpuBlocklightFloodHostStub.cpp
        src/Test/GpuSkylightSeedHostStub.cpp
        src/Test/ChunkBulkBlockLightTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME chunk_bulk_blocklight_test
    COMMAND $<TARGET_FILE:chunk_bulk_blocklight_test>)
set_tests_properties(chunk_bulk_blocklight_test PROPERTIES LABELS "unit;lighting")

cubatarium_add_test(NAME fluid_chunk_io_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/IO/BinaryChunkSerializer.cpp
        src/World/IO/JsonChunkSerializer.cpp
        src/Test/FluidChunkIoTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_spread_level_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/Test/FluidSpreadLevelTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_mesh_faces_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidMeshFacesTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json cubatarium_test_log_stub)

cubatarium_add_test(NAME fog_range_smoother_test
    SOURCES
        src/Test/FogRangeSmootherTest.cpp
        src/Render/Engine/DistanceFog.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME cave_fog_test
    SOURCES
        src/Test/CaveFogTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME seam_absent_neighbor_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/SeamAbsentNeighborTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json cubatarium_test_log_stub)

cubatarium_add_test(NAME greedy_cross_plant_ground_face_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/GreedyCrossPlantGroundFaceTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json cubatarium_test_log_stub)

cubatarium_add_test(NAME underwater_fog_column_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Core/FluidColumnSurfaceQuery.cpp
        src/Test/UnderwaterFogColumnTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME camera_stability_test
    SOURCES
        src/Test/CameraStabilityTest.cpp
    LIBRARIES glm::glm)
