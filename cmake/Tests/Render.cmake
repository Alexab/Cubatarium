cubatarium_add_test(NAME android_gpu_policy_test
    SOURCES
        src/Test/AndroidGpuPolicyTest.cpp
        src/Render/Backend/AndroidGpuPolicy.cpp
        src/Render/Backend/RenderBackendCaps.cpp
    LIBRARIES glog::glog)

cubatarium_add_test(NAME mesh_gpu_store_mdi_test
    SOURCES
        src/Test/MeshGpuStoreMdiTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME greedy_vertex_pool_lifetime_test
    SOURCES
        src/Test/GreedyVertexPoolLifetimeTest.cpp
        src/Render/Engine/GreedyVertexPoolLifetime.cpp)

cubatarium_add_test(NAME gpu_greedy_face_extract_test
    SOURCES
        src/Test/GpuGreedyFaceExtractTest.cpp
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Math/GridMath.cpp
        src/Render/Mesh/ChunkMeshSnapshot.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME greedy_face_batch_storage_test
    SOURCES src/Test/GreedyFaceBatchStorageTest.cpp
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME greedy_face_batch_storage_test
    COMMAND $<TARGET_FILE:greedy_face_batch_storage_test>)
set_tests_properties(greedy_face_batch_storage_test PROPERTIES
    LABELS "unit;memory;streaming" SKIP_RETURN_CODE 77 TIMEOUT 120)

cubatarium_add_test(NAME gpu_extract_mesher_parity_test
    SOURCES
        src/Test/GpuExtractMesherParityTest.cpp
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/LiquidDebugTrace.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF} CUBATARIUM_GPU_EMIT_SOURCE_PATH="${CMAKE_SOURCE_DIR}/src/Render/Mesh/GpuGreedyOpaqueEmit.cpp"
    LIBRARIES glm::glm nlohmann_json::nlohmann_json cubatarium_test_log_stub)

cubatarium_add_test(NAME greedy_transparent_sort_test
    SOURCES
        src/Test/GreedyTransparentSortTest.cpp
        src/Render/Pipeline/GreedyTransparentSort.cpp
        src/Render/Backend/RenderBackendCaps.cpp
        src/Render/Backend/GpuHotPathFallback.cpp
        src/Test/GpuTransparentSortHostStub.cpp
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Math/GridMath.cpp
    DEFINITIONS CUBATARIUM_GLES ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME gpu_skylight_column_seed_test
    SOURCES
        src/Test/GpuSkylightColumnSeedTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME gpu_skylight_merge_test
    SOURCES
        src/World/Chunks/Chunk.cpp
        src/World/Math/FluidCellState.cpp
        src/Test/GpuSkylightMergeTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME gpu_fluid_column_scan_test
    SOURCES
        src/Test/GpuFluidColumnScanTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME docked_overlay_layout_test
    SOURCES
        src/Test/DockedOverlayLayoutTest.cpp
        src/Gui/Layout/DockedOverlayLayout.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME gui_scrollbar_controller_test
    SOURCES
        src/Test/GuiScrollbarControllerTest.cpp
        src/Gui/Core/GuiScrollbarController.cpp)

cubatarium_add_test(NAME gui_widgets_behavior_test
    SOURCES
        src/Test/GuiWidgetsBehaviorTest.cpp
        src/Gui/Core/GuiFocus.cpp
        src/Gui/Core/GuiInputRouter.cpp
        src/Gui/Core/GuiScrollbarController.cpp
        src/Gui/Core/GuiTheme.cpp
        src/Gui/Layout/GuiLayout.cpp
        src/Gui/Widgets/GuiButton.cpp
        src/Gui/Widgets/GuiCheckList.cpp
        src/Gui/Widgets/GuiCheckbox.cpp
        src/Gui/Widgets/GuiDialogFrame.cpp
        src/Gui/Widgets/GuiLabel.cpp
        src/Gui/Widgets/GuiListView.cpp
        src/Gui/Widgets/GuiPanel.cpp
        src/Gui/Widgets/GuiProgressBar.cpp
        src/Gui/Widgets/GuiScrollView.cpp
        src/Gui/Widgets/GuiSlider.cpp
        src/Gui/Widgets/GuiSliderField.cpp
        src/Gui/Widgets/GuiTabBar.cpp
        src/Gui/Widgets/GuiTextInput.cpp
        src/Gui/Widgets/GuiWidget.cpp
    LIBRARIES glm::glm glfw GLEW::GLEW)

cubatarium_add_test(NAME touch_input_bridge_lifecycle_test
    SOURCES
        src/App/Platform/TouchInputBridge.cpp
        src/Test/TouchInputBridgeLifecycleTest.cpp
    LIBRARIES glm::glm)

add_test(NAME touch_input_bridge_lifecycle_test
    COMMAND $<TARGET_FILE:touch_input_bridge_lifecycle_test>)
set_tests_properties(touch_input_bridge_lifecycle_test PROPERTIES LABELS "unit;input")

cubatarium_add_test(NAME fluid_surface_slice_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Core/FluidColumnSurfaceQuery.cpp
        src/Render/Mesh/FluidSurfaceColumnSlice.cpp
        src/Test/GpuFluidColumnScanPreferStub.cpp
        src/Test/FluidSurfaceSliceTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_surface_pack_reuse_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Core/FluidColumnSurfaceQuery.cpp
        src/Render/Mesh/FluidSurfaceColumnSlice.cpp
        src/Test/GpuFluidColumnScanPreferStub.cpp
        src/Test/FluidSurfacePackReuseTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_surface_map_logic_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/World/Core/FluidColumnSurfaceQuery.cpp
        src/World/Core/RuntimeTuning.cpp
        src/Render/Mesh/FluidSurfaceColumnSlice.cpp
        src/Test/GpuFluidColumnScanPreferStub.cpp
        src/Test/FluidSurfaceMapLogicTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME underwater_waterline_test
    SOURCES
        src/Test/UnderwaterWaterlineTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME liquid_viscosity_gate_test
    SOURCES
        ${PHYSICS_FLUID_SIM_SOURCES}
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        src/Test/LiquidViscosityGateTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME liquid_non_renewable_flow_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/Test/LiquidNonRenewableFlowTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME liquid_flow_scenarios_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/Test/LiquidFlowScenariosTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_queue_integration_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/World/Physics/FluidUpdateSet.cpp
        src/Test/FluidQueueIntegrationTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_stable_puddle_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/World/Physics/FluidUpdateSet.cpp
        src/Test/FluidStablePuddleTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_queue_drain_integration_test
    SOURCES
        ${PHYSICS_BLOCKWORLD_TEST_SOURCES}
        ${PHYSICS_FLUID_SIM_SOURCES}
        src/World/Physics/FluidUpdateSet.cpp
        src/Test/FluidQueueDrainIntegrationTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_sim_mesh_integration_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/FluidUpdateSet.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidSimMeshIntegrationTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME fluid_placement_liquid_decor_test
    SOURCES
        ${PHYSICS_MATERIAL_UNIT_SOURCES}
        src/Render/Mesh/ChunkMeshSnapshot.cpp
        src/Render/Mesh/GreedyMesher.cpp
        src/World/Physics/FluidSpreadSystem.cpp
        src/World/Physics/FluidFloodService.cpp
        src/World/Physics/FluidFillPolicy.cpp
        src/World/Physics/FluidTransformSim.cpp
        src/World/Physics/FluidBlockResolver.cpp
        src/World/Physics/FluidUpdateSet.cpp
        src/World/Physics/LiquidDebugTrace.cpp
        src/Test/FluidPlacementLiquidDecorTest.cpp
    DEFINITIONS ${PHYSICS_LIGHT_REGISTRY_DEF}
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
