# Reusable base STATIC libraries compiled once and shared across Cubatarium
# (desktop + Android) and all CTest executables. Keeping these leaf layers in
# static archives avoids recompiling hundreds of duplicate translation units
# across the test suite while preserving archive-level link granularity.

set(CUBATARIUM_CORE_SOURCES
    src/Core/Jobs/JobThreadPool.cpp
    src/Core/Jobs/JobThreadBudget.cpp
    src/Core/Jobs/PipelineAdmission.cpp
    src/Core/Jobs/SharedCpuJobPool.cpp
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
    src/Creatures/Core/RoleAppearancePreset.cpp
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
    src/WorldGen/Core/WorldGenPackLoader.cpp
    src/WorldGen/Core/WorldGenBiomeLoader.cpp
    src/WorldGen/Core/BiomeMapImage.cpp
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

set(CUBATARIUM_WORLDGEN_SOURCES
    src/WorldGen/Core/ProceduralSettings.cpp
    src/WorldGen/Core/ProceduralConfigIO.cpp
    src/WorldGen/Core/WorldSeedParser.cpp
    src/WorldGen/Core/WorldGeneratorRegistry.cpp
    src/WorldGen/Core/WorldGenSets.cpp
    src/WorldGen/Core/WorldGenContentReload.cpp
    src/WorldGen/Core/WorldGenContext.cpp
    src/WorldGen/Core/BlockWorldColumnWriter.cpp
    src/WorldGen/Core/IUWorldGenPipeline.cpp
    src/WorldGen/Core/PipelineChunkPopulator.cpp
    src/WorldGen/Core/PipelineChunkPopulatorDiagnostics.cpp
    src/WorldGen/Core/PipelineFloraRanks.cpp
    src/WorldGen/Core/ProceduralWorldGenFactory.cpp
    src/WorldGen/Stages/WorldGenStages.cpp
    src/WorldGen/Stages/GeologyStage.cpp
    src/WorldGen/Stages/FluidShoreSealer.cpp
    src/WorldGen/Stages/MudflowErosion.cpp
    src/WorldGen/Stages/DensityTerrainFill.cpp
    src/WorldGen/Sampling/OverworldHeightSampler.cpp
    src/WorldGen/Sampling/ClimateSampler.cpp
    src/WorldGen/Sampling/TerrainClimateMapper.cpp
    src/WorldGen/Sampling/DensityRouter.cpp
    src/WorldGen/Sampling/DensityFieldSampler.cpp
    src/WorldGen/Sampling/AquiferSampler.cpp
    src/WorldGen/Sampling/BiomeSampler.cpp
    src/WorldGen/Sampling/SurfaceHeightRefiner.cpp
    src/WorldGen/Sampling/BiomeSurfacePalette.cpp
    src/WorldGen/Sampling/ImageBiomeSource.cpp
    src/WorldGen/Sampling/ColumnSample.cpp
    src/WorldGen/Sampling/CoarseHeightCache.cpp
    src/WorldGen/Pipelines/ComposableWorldGenerator.cpp
    src/WorldGen/Pipelines/WorldGenStageRunner.cpp
    src/WorldGen/Pipelines/ColumnGenerationService.cpp
    src/WorldGen/Features/CaveCarver.cpp
    src/WorldGen/Features/CaveDepthBand.cpp
    src/WorldGen/Features/RavineCarver.cpp
    src/WorldGen/Features/ValleyCarver.cpp
    src/WorldGen/Features/LakeCarver.cpp
    src/WorldGen/Features/OreVeinPlacer.cpp
    src/WorldGen/Features/ObjectPlacementConstraints.cpp
    src/WorldGen/Features/ObjectFeaturePlacer.cpp
    src/WorldGen/Features/ObjectFeatureDiagnostics.cpp
    src/WorldGen/Features/ProceduralTreeBuilder.cpp
    src/WorldGen/Features/ProceduralShrubBuilder.cpp
    src/WorldGen/Features/CaveFeaturePlacer.cpp
    src/WorldGen/Features/ObjectPoolEvaluator.cpp
    src/WorldGen/Features/BuiltinWorldGenFeatures.cpp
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
    src/Gpu/GlHandle.cpp
)

set(CUBATARIUM_GUI_SOURCES
    src/Gui/Batch/UiQuadBatch.cpp
    src/Gui/Batch/UiTexturedQuadBatch.cpp
    src/Gui/Cache/CreatureIconCache.cpp
    src/Gui/Cache/GuiOffscreenIconCacheBase.cpp
    src/Gui/Cache/InventoryIconService.cpp
    src/Gui/Cache/ItemIconCache.cpp
    src/Gui/Cache/ObjectIconCache.cpp
    src/Gui/Core/GuiContext.cpp
    src/Gui/Core/GuiFocus.cpp
    src/Gui/Core/GuiIconSource.cpp
    src/Gui/Core/GuiInputRouter.cpp
    src/Gui/Core/GuiMetrics.cpp
    src/Gui/Core/GuiRenderer.cpp
    src/Gui/Core/GuiScale.cpp
    src/Gui/Core/GuiScreenBase.cpp
    src/Gui/Core/GuiScrollbarController.cpp
    src/Gui/Core/GuiTheme.cpp
    src/Gui/Layout/DockedOverlayLayout.cpp
    src/Gui/Layout/GuiLayout.cpp
    src/Gui/Layout/GuiTooltipLayout.cpp
    src/Gui/Preview/ContentPreviewDock.cpp
    src/Gui/Preview/ContentPreviewRenderer.cpp
    src/Gui/Preview/CreaturePreviewDraw.cpp
    src/Gui/Preview/CreaturePreviewLayout.cpp
    src/Gui/Preview/CreaturePreviewRenderer.cpp
    src/Gui/Preview/ItemLabOverlayRenderer.cpp
    src/Gui/Preview/ItemLabSceneRenderer.cpp
    src/Gui/Preview/ItemPreviewMeshDraw.cpp
    src/Gui/Preview/ItemPreviewRenderer.cpp
    src/Gui/Preview/ObjectPreviewLayout.cpp
    src/Gui/Screens/AnvilScreen.cpp
    src/Gui/Screens/CharacterSheetQa.cpp
    src/Gui/Screens/CharacterSheetRefresh.cpp
    src/Gui/Screens/CharacterSheetScreen.cpp
    src/Gui/Screens/ChestScreen.cpp
    src/Gui/Screens/ConsoleScreen.cpp
    src/Gui/Screens/CraftingScreen.cpp
    src/Gui/Screens/CreativePaletteGrid.cpp
    src/Gui/Screens/CreativePaletteScreen.cpp
    src/Gui/Screens/DeathScreen.cpp
    src/Gui/Screens/HudOverlayExtras.cpp
    src/Gui/Screens/InGameHudScreen.cpp
    src/Gui/Screens/InGameHudStatus.cpp
    src/Gui/Screens/ItemLabScreen.cpp
    src/Gui/Screens/LoadWorldScreen.cpp
    src/Gui/Screens/MainMenuScreen.cpp
    src/Gui/Screens/NewWorldScreen.cpp
    src/Gui/Screens/NewWorldScreenInspect.cpp
    src/Gui/Screens/NpcInteractionScreen.cpp
    src/Gui/Screens/PlayerWindowScreen.cpp
    src/Gui/Screens/SettingsScreen.cpp
    src/Gui/Screens/SettingsScreenLayout.cpp
    src/Gui/Screens/SettingsScreenTabs.cpp
    src/Gui/Screens/WorldGenPaletteContent.cpp
    src/Gui/Screens/WorldGenPaletteScreen.cpp
    src/Gui/Screens/WorldProgressScreen.cpp
    src/Gui/Screens/WorldResourcePacksScreen.cpp
    src/Gui/Widgets/GuiButton.cpp
    src/Gui/Widgets/GuiCheckbox.cpp
    src/Gui/Widgets/GuiCheckList.cpp
    src/Gui/Widgets/GuiDialogFrame.cpp
    src/Gui/Widgets/GuiLabel.cpp
    src/Gui/Widgets/GuiListView.cpp
    src/Gui/Widgets/GuiPanel.cpp
    src/Gui/Widgets/GuiPopupMenu.cpp
    src/Gui/Widgets/GuiPreviewViewport.cpp
    src/Gui/Widgets/GuiProgressBar.cpp
    src/Gui/Widgets/GuiScrollableListBase.cpp
    src/Gui/Widgets/GuiScrollView.cpp
    src/Gui/Widgets/GuiSlider.cpp
    src/Gui/Widgets/GuiSliderField.cpp
    src/Gui/Widgets/GuiSlot.cpp
    src/Gui/Widgets/GuiTabBar.cpp
    src/Gui/Widgets/GuiTextInput.cpp
    src/Gui/Widgets/GuiWidget.cpp
    src/Gui/Widgets/GuiWindow.cpp
    src/Gui/Widgets/HudVitalsWidget.cpp
    src/Gui/Widgets/ResourcePackPickerForm.cpp
    src/Gui/Widgets/WorldGenSettingsForm.cpp
    src/Gui/Widgets/WorldGenSettingsFormBuild.cpp
    src/Gui/Widgets/WorldGenSettingsFormLayout.cpp
    src/Gui/Widgets/WorldViewSettingsForm.cpp
)
if(ANDROID)
    list(APPEND CUBATARIUM_GUI_SOURCES
        src/Gui/Widgets/GuiTouchControls.cpp
        src/Gui/Widgets/GuiTouchControlsLayout.cpp
    )
endif()

set(CUBATARIUM_GAME_SOURCES
    src/Game/CharacterSnapshotService.cpp
    src/Game/CommandSessionService.cpp
    src/Game/CreatureVisualQaSpawner.cpp
    src/Game/GameSession.cpp
    src/Game/GuiViewModels.cpp
    src/Game/Interaction/BlockInputController.cpp
    src/Game/Interaction/PlayerInteractionRouter.cpp
    src/Game/InventoryCatalogService.cpp
    src/Game/InventorySessionService.cpp
    src/Game/InventoryTransferService.cpp
    src/Game/Crafting/WorldCraftingService.cpp
    src/Game/Economy/TradeService.cpp
    src/Game/Fishing/FishingService.cpp
    src/Game/Npc/NpcInteractionRouter.cpp
    src/Game/Survival/SurvivalSystems.cpp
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

add_library(cubatarium_worldgen STATIC ${CUBATARIUM_WORLDGEN_SOURCES})
target_include_directories(cubatarium_worldgen PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_worldgen PUBLIC
    cubatarium_core
    cubatarium_content
    cubatarium_world_data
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

add_library(cubatarium_gui STATIC ${CUBATARIUM_GUI_SOURCES})
add_dependencies(cubatarium_gui cubatarium_version)
target_include_directories(cubatarium_gui PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CUBATARIUM_GENERATED_DIR}
)
target_link_libraries(cubatarium_gui PUBLIC
    cubatarium_core
    cubatarium_gpu
    cubatarium_content
    cubatarium_world_data
    cubatarium_audio
    glm::glm
    nlohmann_json::nlohmann_json
    glog::glog
)
if(ANDROID)
    target_compile_definitions(cubatarium_gui PRIVATE CUBATARIUM_GLES=1)
    target_link_libraries(cubatarium_gui PUBLIC freetype)
else()
    target_link_libraries(cubatarium_gui PUBLIC glfw Freetype::Freetype)
    if(WIN32)
        target_compile_definitions(cubatarium_gui PRIVATE WIN32 GLEW_STATIC)
    endif()
endif()

add_library(cubatarium_game STATIC ${CUBATARIUM_GAME_SOURCES})
target_include_directories(cubatarium_game PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_game PUBLIC
    cubatarium_core
    cubatarium_gpu
    cubatarium_content
    cubatarium_world_data
    cubatarium_audio
    glm::glm
    nlohmann_json::nlohmann_json
    glog::glog
)
if(ANDROID)
    target_compile_definitions(cubatarium_game PRIVATE CUBATARIUM_GLES=1)
else()
    target_link_libraries(cubatarium_game PUBLIC glfw)
    if(WIN32)
        target_compile_definitions(cubatarium_game PRIVATE WIN32 GLEW_STATIC)
    endif()
endif()

set(CUBATARIUM_LIGHTING_SOURCES
    src/World/Lighting/ChunkLighting.cpp
    src/World/Lighting/ChunkRelightSnapshot.cpp
    src/World/Lighting/ChunkRelightSolver.cpp
    src/World/Lighting/AsyncRelightBuilder.cpp
    src/World/Lighting/FullLightingPipeline.cpp
    src/World/Lighting/FlatLightingPipeline.cpp
    src/World/Lighting/LightingPipelineFactory.cpp
)

add_library(cubatarium_lighting STATIC ${CUBATARIUM_LIGHTING_SOURCES})
target_include_directories(cubatarium_lighting PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_lighting PUBLIC
    cubatarium_world_data
    cubatarium_content
    cubatarium_core
    glm::glm
    nlohmann_json::nlohmann_json
    glog::glog
)
if(ANDROID)
    target_compile_definitions(cubatarium_lighting PRIVATE CUBATARIUM_GLES=1)
elseif(WIN32)
    target_compile_definitions(cubatarium_lighting PRIVATE WIN32 GLEW_STATIC)
endif()

set(CUBATARIUM_GAMEPLAY_SIM_SOURCES
    src/World/Physics/BlockUpdateQueue.cpp
    src/World/Physics/FallingBlockRules.cpp
    src/World/Physics/FallingBlockRulesRegistry.cpp
    src/World/Physics/PrimitivePhysicsProfile.cpp
    src/World/Physics/StandardPhysicsProfile.cpp
    src/World/Physics/AdvancedPhysicsProfile.cpp
    src/World/Physics/PhysicsProfileFactory.cpp
    src/World/Physics/CollisionReadiness.cpp
    src/World/Physics/PhysicsChunkDistance.cpp
    src/World/Physics/PhysicsQueuePurge.cpp
    src/World/Physics/MaterialReactionRules.cpp
    src/World/Physics/MaterialReactionRulesRegistry.cpp
    src/World/Collision/VoxelDdaTraversal.cpp
    src/World/Physics/ChunkRebuildQueue.cpp
)

add_library(cubatarium_gameplay_sim STATIC ${CUBATARIUM_GAMEPLAY_SIM_SOURCES})
target_include_directories(cubatarium_gameplay_sim PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_gameplay_sim PUBLIC
    cubatarium_world_data
    cubatarium_content
    cubatarium_core
    glm::glm
    nlohmann_json::nlohmann_json
    glog::glog
)
if(ANDROID)
    target_compile_definitions(cubatarium_gameplay_sim PRIVATE CUBATARIUM_GLES=1)
elseif(WIN32)
    target_compile_definitions(cubatarium_gameplay_sim PRIVATE WIN32 GLEW_STATIC)
endif()

set(CUBATARIUM_WORLD_RUNTIME_SOURCES
    src/World/Streaming/FogAndRdController.cpp
    src/World/Streaming/SoftDeferEmptyTracker.cpp
    src/World/Streaming/FaceDebtRepairQueue.cpp
    src/World/Streaming/MeshEmergeBudgeter.cpp
    src/World/Streaming/MemoryBudgetController.cpp
    src/World/Streaming/ColumnFlowScheduler.cpp
    src/World/Streaming/EnterVisualGate.cpp
    src/World/Streaming/ChunkRenderDemand.cpp
    src/World/View/WorldViewSettings.cpp
    src/World/View/ViewRayMath.cpp
    src/World/Environment/EnvironmentConfig.cpp
    src/World/Environment/WeatherField.cpp
)

add_library(cubatarium_world_runtime STATIC ${CUBATARIUM_WORLD_RUNTIME_SOURCES})
target_include_directories(cubatarium_world_runtime PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(cubatarium_world_runtime PUBLIC
    cubatarium_worldgen
    cubatarium_world_data
    cubatarium_content
    cubatarium_core
    glm::glm
    nlohmann_json::nlohmann_json
    glog::glog
)
if(ANDROID)
    target_compile_definitions(cubatarium_world_runtime PRIVATE CUBATARIUM_GLES=1)
elseif(WIN32)
    target_compile_definitions(cubatarium_world_runtime PRIVATE WIN32 GLEW_STATIC)
endif()

set(CUBATARIUM_STATIC_LIBS
    cubatarium_game
    cubatarium_gui
    cubatarium_audio
    cubatarium_world_runtime
    cubatarium_gameplay_sim
    cubatarium_lighting
    cubatarium_worldgen
    cubatarium_world_data
    cubatarium_content
    cubatarium_gpu
    cubatarium_core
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
