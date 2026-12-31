# Standalone CPU microbenchmark harness for the 5 hot engine kernels
# (BlockRegistry, BiomeSampler, GreedyMesher, ChunkRelightSnapshot,
# VoxelDda + UCreatureSpatialIndex). Deliberately excluded from CTest so it
# never adds runtime to CI test suites.
cubatarium_add_test(NAME cubatarium_microbench
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Mesh/Contracts/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Lighting/ChunkLighting.cpp
        src/World/Lighting/ChunkRelightSnapshot.cpp
        src/World/Lighting/ChunkRelightSolver.cpp
        src/World/Collision/VoxelDdaTraversal.cpp
        src/World/Environment/CreatureSpatialIndex.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/Test/GpuBlocklightFloodHostStub.cpp
        src/Test/GpuSkylightSeedHostStub.cpp
        src/Test/MicrobenchMain.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES cubatarium_worldgen cubatarium_world_data glm::glm nlohmann_json::nlohmann_json cubatarium_test_log_stub)
