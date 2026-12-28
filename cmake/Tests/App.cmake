cubatarium_add_test(NAME position_assignment_audit_test
    SOURCES src/Test/PositionAssignmentAuditTest.cpp
    LIBRARIES glm::glm)
add_test(NAME position_assignment_audit_test COMMAND $<TARGET_FILE:position_assignment_audit_test>)
set_tests_properties(position_assignment_audit_test PROPERTIES LABELS "unit;streaming")

cubatarium_add_test(NAME world_vertical_profile_test
    SOURCES src/Test/WorldVerticalProfileTest.cpp src/World/Math/GridMath.cpp
    LIBRARIES glm::glm)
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
    SOURCES src/Test/FramebufferSurfaceCellTest.cpp src/World/Math/GridMath.cpp
    LIBRARIES glm::glm)
add_test(NAME framebuffer_surface_cell_test COMMAND $<TARGET_FILE:framebuffer_surface_cell_test>)
set_tests_properties(framebuffer_surface_cell_test PROPERTIES LABELS "unit;rendering")

cubatarium_add_test(NAME chunk_load_priority_test
    SOURCES
        src/World/Chunks/ChunkLoadPriority.cpp
        src/Test/ChunkLoadPriorityTest.cpp
    LIBRARIES glm::glm)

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
        src/Audio/AudioEventQueue.cpp
        src/Test/AudioEventQueueTest.cpp)

cubatarium_add_test(NAME audio_settings_json_test
    SOURCES
        src/App/Settings/AudioSettings.cpp
        src/Test/AudioSettingsTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME material_sound_map_test
    SOURCES
        src/Audio/MaterialSoundMap.cpp
        src/Test/MaterialSoundMapTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME footstep_phase_wrap_test
    SOURCES
        src/Creatures/Locomotion/CreatureLocomotionFacts.cpp
        src/Creatures/Locomotion/LocomotionStateDerive.cpp
        src/Test/FootstepPhaseTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME music_manifest_test
    SOURCES
        src/Audio/MusicManifest.cpp
        src/Test/MusicManifestTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME audio_sound_bank_test
    SOURCES
        src/App/Settings/AudioSettings.cpp
        src/Audio/AudioEngine.cpp
        src/Audio/SoundBank.cpp
        src/Audio/SoundManifest.cpp
        src/ThirdParty/miniaudio.cpp
        src/Audio/AudioApi.cpp
        src/Audio/AudioDirector.cpp
        src/Audio/AudioEventQueue.cpp
        src/Audio/MaterialSoundMap.cpp
        src/Audio/MusicManifest.cpp
        src/Test/SoundBankTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})

cubatarium_add_test(NAME audio_motion_test
    SOURCES
        src/Creatures/Locomotion/CreatureLocomotionFacts.cpp
        src/Creatures/Locomotion/LocomotionStateDerive.cpp
        src/Test/MotionAudioTest.cpp
    LIBRARIES glm::glm)

cubatarium_add_test(NAME audio_emitter_scan_test
    SOURCES
        src/Test/WorldEmitterScanTest.cpp)

cubatarium_add_test(NAME audio_ambience_test
    SOURCES
        src/Audio/MaterialSoundMap.cpp
        src/Test/AmbienceMixTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json)

cubatarium_add_test(NAME commands_console_test
    SOURCES
        src/Commands/CommandRegistry.cpp
        src/Console/ConsoleCommandHistory.cpp
        src/Console/ConsoleInputSanitize.cpp
        src/Test/CommandsConsoleTest.cpp)
add_test(NAME commands_console_test COMMAND $<TARGET_FILE:commands_console_test>)
set_tests_properties(commands_console_test PROPERTIES LABELS "unit;commands")

cubatarium_add_test(NAME job_stage_trace_test
    SOURCES
        src/World/Diagnostics/JobStageTrace.cpp
        src/Test/JobStageTraceTest.cpp)
add_test(NAME job_stage_trace_test COMMAND $<TARGET_FILE:job_stage_trace_test>)
set_tests_properties(job_stage_trace_test PROPERTIES LABELS "unit;diagnostics")

cubatarium_add_test(NAME frame_perf_monitor_jsonl_test
    SOURCES
        src/App/Diagnostics/PerfJsonlWriter.cpp
        src/App/Diagnostics/JobTraceShutdownDumper.cpp
        src/Core/Memory/ProcessMemorySampler.cpp
        src/World/Diagnostics/JobStageTrace.cpp
        src/Test/FramePerfMonitorJsonlTest.cpp
    LIBRARIES nlohmann_json::nlohmann_json)
add_test(NAME frame_perf_monitor_jsonl_test
    COMMAND $<TARGET_FILE:frame_perf_monitor_jsonl_test>)
set_tests_properties(frame_perf_monitor_jsonl_test
    PROPERTIES LABELS "unit;diagnostics")
