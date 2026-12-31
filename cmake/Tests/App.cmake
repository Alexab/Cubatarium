cubatarium_add_test(NAME position_assignment_audit_test
    SOURCES src/Test/PositionAssignmentAuditTest.cpp
    LIBRARIES glm::glm)
add_test(NAME position_assignment_audit_test COMMAND $<TARGET_FILE:position_assignment_audit_test>)
set_tests_properties(position_assignment_audit_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME world_vertical_profile_test
    SOURCES src/Test/WorldVerticalProfileTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)
add_test(NAME world_vertical_profile_test COMMAND $<TARGET_FILE:world_vertical_profile_test>)
set_tests_properties(world_vertical_profile_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME mesh_reconcile_snapshot_test
    SOURCES src/Test/MeshReconcileSnapshotTest.cpp
    LIBRARIES glm::glm)
add_test(NAME mesh_reconcile_snapshot_test COMMAND $<TARGET_FILE:mesh_reconcile_snapshot_test>)
set_tests_properties(mesh_reconcile_snapshot_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME light_cache_certificate_test
    SOURCES src/Test/LightCacheCertificateTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME light_cache_certificate_test COMMAND $<TARGET_FILE:light_cache_certificate_test>)
set_tests_properties(light_cache_certificate_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME diagnostic_flight_controller_test
    SOURCES src/Test/DiagnosticFlightControllerTest.cpp
            src/App/Diagnostics/DiagnosticFlightController.cpp
    LIBRARIES glm::glm)
add_test(NAME diagnostic_flight_controller_test COMMAND $<TARGET_FILE:diagnostic_flight_controller_test>)
set_tests_properties(diagnostic_flight_controller_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME diagnostic_flight_replay_test
    SOURCES src/Test/DiagnosticFlightReplayTest.cpp
            src/App/Diagnostics/DiagnosticFlightController.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME diagnostic_flight_replay_test COMMAND $<TARGET_FILE:diagnostic_flight_replay_test>)
set_tests_properties(diagnostic_flight_replay_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME diagnostic_flight_replay
    SOURCES src/App/Diagnostics/DiagnosticFlightReplayMain.cpp
            src/App/Diagnostics/DiagnosticFlightController.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME diagnostic_world_actions_test
    SOURCES src/Test/DiagnosticWorldActionsTest.cpp
    LIBRARIES glm::glm nlohmann_json::nlohmann_json)
add_test(NAME diagnostic_world_actions_test COMMAND $<TARGET_FILE:diagnostic_world_actions_test>)
set_tests_properties(diagnostic_world_actions_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME framebuffer_surface_cell_test
    SOURCES src/Test/FramebufferSurfaceCellTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)
add_test(NAME framebuffer_surface_cell_test COMMAND $<TARGET_FILE:framebuffer_surface_cell_test>)
set_tests_properties(framebuffer_surface_cell_test PROPERTIES LABELS "unit;rendering")

cubatarium_add_test(NAME chunk_load_priority_test
    SOURCES
        src/Test/ChunkLoadPriorityTest.cpp
    LIBRARIES cubatarium_world_data glm::glm)

cubatarium_add_test(NAME completed_job_queue_test
    SOURCES
        src/Test/CompletedJobQueueTest.cpp)

cubatarium_add_test(NAME ready_data_admission_test
    SOURCES src/Test/ReadyDataAdmissionTest.cpp
    LIBRARIES glm::glm)
add_test(NAME ready_data_admission_test COMMAND $<TARGET_FILE:ready_data_admission_test>)
set_tests_properties(ready_data_admission_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME audio_event_queue_test
    SOURCES
        src/Test/AudioEventQueueTest.cpp
    LIBRARIES cubatarium_audio)

cubatarium_add_test(NAME audio_settings_json_test
    SOURCES
        src/Test/AudioSettingsTest.cpp
    LIBRARIES cubatarium_audio nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME material_sound_map_test
    SOURCES
        src/Test/MaterialSoundMapTest.cpp
    LIBRARIES cubatarium_audio nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME footstep_phase_wrap_test
    SOURCES
        src/Creatures/Locomotion/CreatureLocomotionFacts.cpp
        src/Test/FootstepPhaseTest.cpp
    LIBRARIES cubatarium_content glm::glm)

cubatarium_add_test(NAME music_manifest_test
    SOURCES
        src/Test/MusicManifestTest.cpp
    LIBRARIES cubatarium_audio nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME audio_sound_bank_test
    SOURCES
        src/Test/SoundBankTest.cpp
    LIBRARIES cubatarium_audio nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})

cubatarium_add_test(NAME audio_motion_test
    SOURCES
        src/Creatures/Locomotion/CreatureLocomotionFacts.cpp
        src/Test/MotionAudioTest.cpp
    LIBRARIES cubatarium_content glm::glm)

cubatarium_add_test(NAME audio_emitter_scan_test
    SOURCES
        src/Test/WorldEmitterScanTest.cpp)

cubatarium_add_test(NAME audio_ambience_test
    SOURCES
        src/Test/AmbienceMixTest.cpp
    LIBRARIES cubatarium_audio nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME commands_console_test
    SOURCES
        src/Test/CommandsConsoleTest.cpp
    LIBRARIES cubatarium_content)
add_test(NAME commands_console_test COMMAND $<TARGET_FILE:commands_console_test>)
set_tests_properties(commands_console_test PROPERTIES LABELS "unit;commands")

cubatarium_add_test(NAME job_stage_trace_test
    SOURCES
        src/Test/JobStageTraceTest.cpp
    LIBRARIES cubatarium_world_data)
add_test(NAME job_stage_trace_test COMMAND $<TARGET_FILE:job_stage_trace_test>)
set_tests_properties(job_stage_trace_test PROPERTIES LABELS "unit;diagnostics")

cubatarium_add_test(NAME frame_perf_monitor_jsonl_test
    SOURCES
        src/App/Diagnostics/PerfJsonlWriter.cpp
        src/App/Diagnostics/JobTraceShutdownDumper.cpp
        src/Test/FramePerfMonitorJsonlTest.cpp
    LIBRARIES cubatarium_world_data nlohmann_json::nlohmann_json)
add_test(NAME frame_perf_monitor_jsonl_test
    COMMAND $<TARGET_FILE:frame_perf_monitor_jsonl_test>)
set_tests_properties(frame_perf_monitor_jsonl_test
    PROPERTIES LABELS "unit;diagnostics")

cubatarium_add_test(NAME content_type_registry_test
    SOURCES
        src/Content/ContentTypeRegistry.cpp
        src/Creatures/Visual/CreatureRigidModelLoader.cpp
        src/World/Objects/ObjectLibrary.cpp
        src/ResourcePacks/ResourcePack.cpp
        src/Render/Textures/TextureBase.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/Test/ContentTypeRegistryTest.cpp
    DEFINITIONS CUBATARIUM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    LIBRARIES cubatarium_world_data cubatarium_test_log_stub)
add_test(NAME content_type_registry_test
    COMMAND $<TARGET_FILE:content_type_registry_test>)
set_tests_properties(content_type_registry_test
    PROPERTIES LABELS "unit;content")

cubatarium_add_test(NAME resource_pack_resolver_test
    SOURCES
        src/ResourcePacks/ResourcePackResolver.cpp
        src/ResourcePacks/ResourcePack.cpp
        src/Render/Textures/TextureBase.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/WorldGen/Core/ProceduralSettings.cpp
        src/WorldGen/Core/WorldGeneratorRegistry.cpp
        src/Test/Support/ComposableGeneratorTestStub.cpp
        src/Test/ResourcePackResolverTest.cpp
    LIBRARIES cubatarium_content cubatarium_test_log_stub)
add_test(NAME resource_pack_resolver_test
    COMMAND $<TARGET_FILE:resource_pack_resolver_test>)
set_tests_properties(resource_pack_resolver_test
    PROPERTIES LABELS "unit;content")

cubatarium_add_test(NAME procedural_config_io_test
    SOURCES
        src/WorldGen/Core/ProceduralConfigIO.cpp
        src/WorldGen/Core/ProceduralSettings.cpp
        src/WorldGen/Core/WorldGeneratorRegistry.cpp
        src/Test/Support/ComposableGeneratorTestStub.cpp
        src/WorldGen/Core/WorldSeedParser.cpp
        src/Test/ProceduralConfigIoTest.cpp
    LIBRARIES cubatarium_content)
add_test(NAME procedural_config_io_test
    COMMAND $<TARGET_FILE:procedural_config_io_test>)
set_tests_properties(procedural_config_io_test
    PROPERTIES LABELS "unit;worldgen")

cubatarium_add_test(NAME config_store_test
    SOURCES
        src/App/ConfigStore.cpp
        src/App/LegacyConfigAdapter.cpp
        src/App/Settings/UiSettings.cpp
        src/Core/Settings/RenderSettings.cpp
        src/Core/Settings/GraphicsQualityProfile.cpp
        src/App/RuntimeTuningConfig.cpp
        src/ResourcePacks/ResourcePack.cpp
        src/ResourcePacks/ResourcePackResolver.cpp
        src/Render/Textures/TextureBase.cpp
        src/Core/Memory/StbiImageCodec.cpp
        src/World/Environment/EnvironmentConfig.cpp
        src/World/Diagnostics/CreatureMovementDiagnostics.cpp
        src/WorldGen/Core/ProceduralConfigIO.cpp
        src/WorldGen/Core/ProceduralSettings.cpp
        src/WorldGen/Core/WorldGeneratorRegistry.cpp
        src/WorldGen/Core/WorldSeedParser.cpp
        src/Test/Support/ComposableGeneratorTestStub.cpp
        src/Test/ConfigStoreTest.cpp
    LIBRARIES cubatarium_world_data cubatarium_audio cubatarium_test_log_stub)
add_test(NAME config_store_test
    COMMAND $<TARGET_FILE:config_store_test>)
set_tests_properties(config_store_test
    PROPERTIES LABELS "unit;config")

cubatarium_add_test(NAME autosave_controller_unit_test
    SOURCES
        src/App/AutosaveController.cpp
        src/Test/AutosaveControllerTest.cpp
    LIBRARIES cubatarium_core)
add_test(NAME autosave_controller_unit_test
    COMMAND $<TARGET_FILE:autosave_controller_unit_test>)
set_tests_properties(autosave_controller_unit_test
    PROPERTIES LABELS "unit;app")

if(TARGET CubatariumObjects_world_core)
  cubatarium_add_test(NAME application_controllers_test
      SOURCES
          src/Test/ApplicationControllersTest.cpp
      LIBRARIES CubatariumCompileConfig ${CUBATARIUM_STATIC_LIBS}
      WIN32_LIBRARIES dbghelp)
  foreach(_source_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
    if(NOT _source_group STREQUAL "src")
      target_sources(application_controllers_test PRIVATE $<TARGET_OBJECTS:CubatariumObjects_${_source_group}>)
    endif()
  endforeach()
  add_test(NAME application_controllers_test
      COMMAND $<TARGET_FILE:application_controllers_test>)
  set_tests_properties(application_controllers_test
      PROPERTIES LABELS "unit;app")

  cubatarium_add_test(NAME world_commands_test
      SOURCES
          src/Test/WorldCommandsTest.cpp
      LIBRARIES CubatariumCompileConfig ${CUBATARIUM_STATIC_LIBS}
      WIN32_LIBRARIES dbghelp)
  foreach(_source_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
    if(NOT _source_group STREQUAL "src")
      target_sources(world_commands_test PRIVATE $<TARGET_OBJECTS:CubatariumObjects_${_source_group}>)
    endif()
  endforeach()
  add_test(NAME world_commands_test
      COMMAND $<TARGET_FILE:world_commands_test>)
  set_tests_properties(world_commands_test
      PROPERTIES LABELS "unit;commands")

  cubatarium_add_test(NAME gui_decoupled_screens_test
      SOURCES
          src/Test/GuiDecoupledScreensTest.cpp
      LIBRARIES CubatariumCompileConfig ${CUBATARIUM_STATIC_LIBS}
      WIN32_LIBRARIES dbghelp)
  foreach(_source_group IN LISTS CUBATARIUM_OBJECT_GROUPS)
    if(NOT _source_group STREQUAL "src")
      target_sources(gui_decoupled_screens_test PRIVATE $<TARGET_OBJECTS:CubatariumObjects_${_source_group}>)
    endif()
  endforeach()
  add_test(NAME gui_decoupled_screens_test
      COMMAND $<TARGET_FILE:gui_decoupled_screens_test>)
  set_tests_properties(gui_decoupled_screens_test
      PROPERTIES LABELS "unit;gui")
endif()
