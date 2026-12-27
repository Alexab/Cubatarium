cubatarium_add_test(NAME terrain_column_util_test
    SOURCES
        src/World/Chunks/Chunk.cpp
        src/World/Chunks/ChunkManager.cpp
        src/World/Chunks/ChunkBuffer.cpp
        src/World/Chunks/TerrainColumnUtil.cpp
        src/World/Core/BlockWorld.cpp
        src/World/Core/IUBlockWriter.cpp
        src/Blocks/BlockRegistry.cpp
        src/Blocks/BlockDefinition.cpp
        src/Blocks/BlockDefinitionStorage.cpp
        src/World/Physics/MaterialReactionRules.cpp
        src/World/Physics/MaterialReactionRulesRegistry.cpp
        src/World/Math/FluidCellState.cpp
        src/World/Math/GridMath.cpp
        src/Test/TerrainColumnUtilTest.cpp
    DEFINITIONS CUTUM_PHYSICS_LIGHT_REGISTRY
    LIBRARIES glm::glm)

cubatarium_add_test(NAME chunk_residency_trace_test
    SOURCES src/Test/ChunkResidencyTraceTest.cpp
    LIBRARIES glm::glm Threads::Threads)
add_test(NAME chunk_residency_trace_overflow_test
    COMMAND $<TARGET_FILE:chunk_residency_trace_test> overflow)
set_tests_properties(chunk_residency_trace_overflow_test PROPERTIES LABELS "unit")
add_test(NAME chunk_residency_trace_start_column_test
    COMMAND $<TARGET_FILE:chunk_residency_trace_test> start)
set_tests_properties(chunk_residency_trace_start_column_test PROPERTIES LABELS "unit")
add_test(NAME chunk_residency_trace_secondary_test
    COMMAND $<TARGET_FILE:chunk_residency_trace_test> secondary)
add_test(NAME chunk_residency_trace_secondary_overflow_test
    COMMAND $<TARGET_FILE:chunk_residency_trace_test> secondary-overflow)
set_tests_properties(chunk_residency_trace_secondary_test
    chunk_residency_trace_secondary_overflow_test PROPERTIES LABELS "unit")

cubatarium_add_test(NAME chunk_streamer_committed_column_test
    SOURCES
        src/World/IO/BinaryChunkSerializer.cpp
        src/World/Chunks/Chunk.cpp
        src/World/Chunks/ChunkManager.cpp
        src/World/Chunks/ChunkBuffer.cpp
        src/World/Chunks/TerrainColumnUtil.cpp
        src/World/Chunks/ChunkStreamer.cpp
        src/World/Chunks/ChunkLoadPriority.cpp
        src/World/Physics/CollisionReadiness.cpp
        src/World/Core/RuntimeTuning.cpp
        src/World/Core/BlockWorld.cpp
        src/World/Core/IUBlockWriter.cpp
        src/Blocks/BlockRegistry.cpp
        src/Blocks/BlockDefinition.cpp
        src/Blocks/BlockDefinitionStorage.cpp
        src/World/Physics/MaterialReactionRules.cpp
        src/World/Physics/MaterialReactionRulesRegistry.cpp
        src/World/Math/FluidCellState.cpp
        src/World/Math/GridMath.cpp
        src/Test/ChunkStreamerCommittedColumnTest.cpp
    DEFINITIONS CUTUM_PHYSICS_LIGHT_REGISTRY
    LIBRARIES glm::glm nlohmann_json::nlohmann_json cubatarium_test_log_stub)

cubatarium_add_test(NAME negative_height_storage_test
    SOURCES
        src/Core/Jobs/JobThreadPool.cpp
        src/Core/Jobs/JobThreadBudget.cpp
        src/App/Platform/WorkerJobKind.cpp
        src/World/IO/AsyncChunkIO.cpp
        src/World/Chunks/Chunk.cpp
        src/World/Chunks/ChunkManager.cpp
        src/World/Chunks/ChunkBuffer.cpp
        src/World/Chunks/TerrainColumnUtil.cpp
        src/World/Core/BlockWorld.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/World/Lighting/LightUtil.cpp
        src/World/Core/IUBlockWriter.cpp
        src/World/IO/BinaryChunkSerializer.cpp
        src/World/IO/JsonChunkSerializer.cpp
        src/World/IO/ChunkStorageService.cpp
        src/World/IO/ChunkStorageTypes.cpp
        src/Blocks/BlockRegistry.cpp
        src/Blocks/BlockDefinition.cpp
        src/Blocks/BlockDefinitionStorage.cpp
        src/World/Physics/MaterialReactionRules.cpp
        src/World/Physics/MaterialReactionRulesRegistry.cpp
        src/World/Math/FluidCellState.cpp
        src/World/Math/GridMath.cpp
        src/Test/NegativeHeightStorageTest.cpp
    DEFINITIONS CUTUM_PHYSICS_LIGHT_REGISTRY
    LIBRARIES glm::glm nlohmann_json::nlohmann_json Threads::Threads cubatarium_test_log_stub)

# Stage 5 save integrity: atomic writer, column commit records, quarantine,
# storage format refusal, block id table, worker exception reporting.
cubatarium_add_test(NAME save_integrity_test
    SOURCES
        src/Core/Jobs/JobThreadPool.cpp
        src/Core/Jobs/JobThreadBudget.cpp
        src/App/Platform/WorkerJobKind.cpp
        src/World/IO/AsyncChunkIO.cpp
        src/World/Chunks/Chunk.cpp
        src/World/Chunks/ChunkManager.cpp
        src/World/Chunks/ChunkBuffer.cpp
        src/World/Chunks/TerrainColumnUtil.cpp
        src/World/Core/BlockWorld.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/World/Lighting/LightUtil.cpp
        src/World/Core/IUBlockWriter.cpp
        src/World/IO/BinaryChunkSerializer.cpp
        src/World/IO/JsonChunkSerializer.cpp
        src/World/IO/ChunkStorageService.cpp
        src/World/IO/ChunkStorageTypes.cpp
        src/Blocks/BlockRegistry.cpp
        src/Blocks/BlockDefinition.cpp
        src/Blocks/BlockDefinitionStorage.cpp
        src/World/Physics/MaterialReactionRules.cpp
        src/World/Physics/MaterialReactionRulesRegistry.cpp
        src/World/Math/FluidCellState.cpp
        src/World/Math/GridMath.cpp
        src/Test/SaveIntegrityTest.cpp
    DEFINITIONS CUTUM_PHYSICS_LIGHT_REGISTRY
    LIBRARIES glm::glm nlohmann_json::nlohmann_json Threads::Threads cubatarium_test_log_stub)

cubatarium_add_test(NAME world_mesh_service_test
    SOURCES
        src/Render/Mesh/ChunkDirtySet.cpp
        src/Test/WorldMeshServiceTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME chunk_dirty_storage_source_test
    SOURCES
        src/Render/Mesh/ChunkDirtySet.cpp
        src/Test/ChunkDirtyStorageSourceTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME chunk_mesh_revision_test
    SOURCES
        src/Render/Mesh/ChunkMeshRevisionRegistry.cpp
        src/Test/ChunkMeshRevisionTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME terrain_mesh_dirty_seam_test
    SOURCES
        src/World/Math/GridMath.cpp
        src/Test/TerrainMeshDirtySeamTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME packed_quad_parity_test
    SOURCES
        src/Test/PackedQuadParityTest.cpp
    DEFINITIONS CUBATARIUM_PACKED_SHADER_PATH="${CMAKE_SOURCE_DIR}/shaders/vshader_packed_greedy.glsl"
    LIBRARIES glm::glm cubatarium_test_log_stub)
