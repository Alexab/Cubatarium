# Reusable base STATIC libraries compiled once and shared across Cubatarium
# (desktop + Android) and all CTest executables. Keeping these leaf layers in
# static archives avoids recompiling hundreds of duplicate translation units
# across the test suite while preserving archive-level link granularity.

set(CUBATARIUM_CORE_SOURCES
    src/Core/Jobs/JobThreadPool.cpp
    src/Core/Jobs/JobThreadBudget.cpp
    src/Core/Jobs/PipelineAdmission.cpp
    src/Core/Progress/LatestProgressSink.cpp
    src/Core/Memory/ProcessMemorySampler.cpp
    src/Core/Platform/GameDataRoot.cpp
    src/Core/Platform/WorkerJobKind.cpp
)

set(CUBATARIUM_CONTENT_SOURCES
    src/Blocks/BlockDefinition.cpp
    src/Blocks/BlockDefinitionStorage.cpp
    src/ResourcePacks/BlockNameUtil.cpp
    src/ResourcePacks/TextureOverrides.cpp
    src/Items/ItemDefinitionStorage.cpp
    src/Items/ToolCapabilities.cpp
    src/Items/ItemVisualPresetLibrary.cpp
    src/Creatures/Core/CreatureCatalogTypes.cpp
    src/Creatures/Definition/CreatureDefinitionStorage.cpp
    src/Creatures/Definition/SkinDefinitionStorage.cpp
    src/Creatures/Stats/CreatureStatsDefaults.cpp
    src/Creatures/Stats/CreatureStatsJson.cpp
    src/Creatures/Locomotion/LocomotionTypes.cpp
    src/Creatures/Locomotion/LocomotionStateDerive.cpp
    src/Game/Crafting/RecipeRegistry.cpp
    src/Game/Economy/ResourceEconomy.cpp
    src/Commands/CommandRegistry.cpp
    src/Console/ConsoleCommandHistory.cpp
    src/Console/ConsoleInputSanitize.cpp
    src/WorldGen/Core/Noise.cpp
    src/WorldGen/Core/WorldGenStageMask.cpp
    src/WorldGen/Core/WorldGenRefs.cpp
    src/WorldGen/Core/WorldGenPack.cpp
    src/WorldGen/Core/WorldGenContentPin.cpp
    src/WorldGen/Core/WorldGenContentPinTls.cpp
    src/WorldGen/Core/WorldGenBlockResolver.cpp
    src/WorldGen/Features/ObjectFeatureConfig.cpp
    src/WorldGen/Sampling/BiomeRegistry.cpp
)

set(CUBATARIUM_WORLD_DATA_SOURCES
    src/World/Math/GridMath.cpp
    src/World/Math/FluidCellState.cpp
    src/World/Chunks/Chunk.cpp
    src/World/Chunks/ChunkBuffer.cpp
    src/World/Chunks/ChunkManager.cpp
    src/World/Chunks/ChunkGenerationToken.cpp
    src/World/Chunks/ChunkLoadPriority.cpp
    src/World/Chunks/StreamingAltitudePolicy.cpp
    src/World/Chunks/TerrainColumnUtil.cpp
    src/World/Core/BlockCountTracker.cpp
    src/World/Core/BlockWorld.cpp
    src/World/Core/IUBlockWriter.cpp
    src/World/Core/RuntimeTuning.cpp
    src/World/Diagnostics/JobStageTrace.cpp
    src/World/IO/ChunkStorageTypes.cpp
    src/World/IO/BinaryChunkSerializer.cpp
    src/World/IO/JsonChunkSerializer.cpp
    src/World/Objects/ObjectUtil.cpp
    src/World/Lighting/LightUtil.cpp
    src/World/Physics/FluidBlockResolver.cpp
    src/World/Physics/FluidFloodService.cpp
    src/World/Physics/FluidFillPolicy.cpp
    src/World/Physics/FluidTransformSim.cpp
    src/World/Physics/LiquidDebugTrace.cpp
    src/World/Physics/FluidUpdateSet.cpp
)

set(CUBATARIUM_AUDIO_SOURCES
    src/Audio/AudioApi.cpp
    src/Audio/AudioEventQueue.cpp
    src/Audio/MaterialSoundMap.cpp
    src/Audio/MusicManifest.cpp
    src/Audio/SoundManifest.cpp
    src/Audio/SoundBank.cpp
    src/Audio/AudioEngine.cpp
    src/Audio/AudioDirector.cpp
    src/Core/Settings/AudioSettings.cpp
    src/ThirdParty/miniaudio.cpp
)

set(CUBATARIUM_GPU_SOURCES
    src/Gpu/RenderBackendCaps.cpp
    src/Gpu/RenderBackendCapsProbe.cpp
    src/Gpu/ComputeProgram.cpp
)

add_library(cubatarium_core STATIC ${CUBATARIUM_CORE_SOURCES})
target_include_directories(cubatarium_core PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_library(cubatarium_gpu STATIC ${CUBATARIUM_GPU_SOURCES})
target_include_directories(cubatarium_gpu PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_gpu PUBLIC glog::glog)
if(ANDROID)
    target_compile_definitions(cubatarium_gpu PRIVATE CUBATARIUM_GLES=1)
    target_link_libraries(cubatarium_gpu PUBLIC ${glesv3-lib})
else()
    target_link_libraries(cubatarium_gpu PUBLIC OpenGL::GL GLEW::GLEW)
endif()

add_library(cubatarium_content STATIC ${CUBATARIUM_CONTENT_SOURCES})
target_include_directories(cubatarium_content PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_content PUBLIC
    cubatarium_core
    glm::glm
    nlohmann_json::nlohmann_json
)

add_library(cubatarium_world_data STATIC ${CUBATARIUM_WORLD_DATA_SOURCES})
target_include_directories(cubatarium_world_data PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_world_data PUBLIC
    cubatarium_core
    cubatarium_content
    glm::glm
    nlohmann_json::nlohmann_json
)

add_library(cubatarium_audio STATIC ${CUBATARIUM_AUDIO_SOURCES})
target_include_directories(cubatarium_audio PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_audio PUBLIC
    cubatarium_core
    glm::glm
    nlohmann_json::nlohmann_json
)
if(WIN32)
    target_link_libraries(cubatarium_audio PUBLIC ole32 uuid)
elseif(ANDROID)
    target_link_libraries(cubatarium_audio PUBLIC dl m)
elseif(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(cubatarium_audio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
endif()

set(CUBATARIUM_STATIC_LIBS
    cubatarium_core
    cubatarium_gpu
    cubatarium_content
    cubatarium_world_data
    cubatarium_audio
)

foreach(_static_lib IN LISTS CUBATARIUM_STATIC_LIBS)
    target_compile_definitions(${_static_lib} PRIVATE
        $<$<CONFIG:Debug>:CUBATARIUM_DEBUG>
    )
    if(MSVC)
        target_compile_options(${_static_lib} PRIVATE /MP)
    endif()
    if(CUBATARIUM_MSVC_DESKTOP)
        set_property(TARGET ${_static_lib} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        if(CUBATARIUM_RELEASE_SYMBOLS)
            target_compile_options(${_static_lib} PRIVATE $<$<CONFIG:Release>:/Zi>)
        endif()
    endif()
endforeach()
