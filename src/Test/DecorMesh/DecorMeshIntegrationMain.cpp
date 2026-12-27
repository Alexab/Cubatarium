#include "Test/DecorMesh/DecorMeshTestCommon.h"

using namespace decor_mesh_test;

int main(int argc, char **argv)
{
  if (argc == 3 && std::string_view(argv[1]) == "--light-sample-admission")
  {
    try { cutum::light_sample_admission_fixture::Run(argv[2]); return 0; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
  }
  if ((argc == 4 && (std::string_view(argv[1]) == "--modern-pending-source-gate" ||
                     std::string_view(argv[1]) == "--modern-pending-source-admission")) ||
      (argc == 3 && std::string_view(argv[1]) == "--running-mesh-render-light-catalog"))
  {
    try
    {
      if (argc == 4 && std::string_view(argv[1]) == "--modern-pending-source-admission")
        cutum::modern_pending_source_admission_fixture::Run(argv[2], argv[3]);
      else if (argc == 4)
        return cutum::modern_pending_source_gate_fixture::Run(argv[2], argv[3]) ? 0 : 1;
      else
        RunRunningMeshRenderLightCatalog(argv[2]);
      return 0;
    }
    catch (const std::exception &error)
    {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }
#if defined(SECTION_LIGHT_BINDING_DRIVER) && CUTUM_WINDOWS_GPU_MEMORY_API
  if ((argc == 3 && std::string(argv[1]) == "--windows-gpu-memory-process") ||
      (argc == 4 && std::string(argv[1]) == "--windows-gpu-memory-process-child"))
  {
    try
    {
      if (argc == 3)
        return cutum::windows_gpu_process_fixture::Run(argv[2]);
      return cutum::windows_gpu_process_fixture::RunChild(
          reinterpret_cast<HANDLE>(std::stoull(argv[2])), reinterpret_cast<HANDLE>(std::stoull(argv[3])));
    }
    catch (const std::exception &error)
    {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }
#endif
  if(argc==3 && std::string(argv[1])=="--catalog-queue-owners"){
    RunCatalogMeshQueueOwners(argv[2]);return 0;
  }
  if(argc==3 && std::string(argv[1])=="--catalog-running-mesh-owner-join"){
    RunRunningMeshCatalogJoin(argv[2]);return 0;
  }
  const std::shared_ptr<cutum::UBlockDefinitionStorage> definitions =
      MakeDefinitions();
  cutum::UBlockRegistry registry(nullptr, definitions);

  if (argc == 2 && std::string_view(argv[1]) == "--cross-unrelated-demand")
  {
    TestCrossUnrelatedDemand(registry);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--fluid-medium-volume")
  {
    TestFluidMediumVolume(registry, *definitions);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--early-cpu-fluid-surface-budget")
  {
    TestEarlyCpuFluidSurfaceBudget(registry, *definitions);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--selected-light-publication-hold")
  {
    cutum::selected_light_publication_fixture::Run(registry, definitions.get(), kStone, Expect);
    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--mesh-pre-credit-memory")
  {
    TestCpuMeshBeforeResultCredit(registry, definitions.get());
    return 0;
  }

  if (argc == 3 && std::string_view(argv[1]) == "--mesh-worker-allocation-baseline")
  {
    const auto prefix = std::stoull(argv[2]);
    TestMeshWorkerAllocationRefusal(registry, definitions.get(), true, prefix, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-worker-allocation")
  {
    for (const bool replace : {false, true})
    {
      const auto prefixes = TestMeshWorkerAllocationRefusal(
          registry, definitions.get(), replace, SIZE_MAX);
      for (size_t n = 0; n < prefixes; ++n)
        TestMeshWorkerAllocationRefusal(registry, definitions.get(), replace, n);
    }
    const auto cache_prefixes = TestCacheWorkerAllocationRefusal(
        registry, definitions.get(), SIZE_MAX);
    for (size_t n = 0; n < cache_prefixes; ++n)
      TestCacheWorkerAllocationRefusal(registry, definitions.get(), n);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-allocation-baseline")
  {
    TestSaturatedCaptureCommit(true);
    // The store control intentionally observes an unreleased credit. Run it last.
    for (const auto path : {CaptureAdmissionPath::Prefetch, CaptureAdmissionPath::Schedule,
                            CaptureAdmissionPath::Store})
      TestCaptureAllocationRefusal(registry, definitions.get(), path, 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-worker-handoff")
  {
    for (const auto probe : {WorkerCaptureProbe::Admission, WorkerCaptureProbe::Delivery})
    {
      const auto prefixes = TestWorkerCaptureHandoff(registry, definitions.get(), probe, SIZE_MAX);
      Expect(prefixes > 0, "worker handoff observes allocations to exercise");
      for (size_t prefix = 0; prefix < prefixes; ++prefix)
        TestWorkerCaptureHandoff(registry, definitions.get(), probe, prefix);
    }
    TestWorkerCaptureHandoff(registry, definitions.get(), WorkerCaptureProbe::Eviction, 0);
    TestWorkerCaptureHandoff(registry, definitions.get(), WorkerCaptureProbe::Stale, SIZE_MAX);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-allocation-refusal")
  {
    for (const auto path : {CaptureAdmissionPath::Store, CaptureAdmissionPath::Prefetch,
                            CaptureAdmissionPath::Schedule})
    {
      const auto prefixes = TestCaptureAllocationRefusal(registry, definitions.get(), path, SIZE_MAX);
      for (size_t n = 0; n < prefixes; ++n)
        TestCaptureAllocationRefusal(registry, definitions.get(), path, n);
    }
    TestSaturatedCaptureCommit();
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-boundary-and-repair-baseline")
  {
    TestReturnedMeshAdmissionRefusal(registry, definitions.get(), MeshPublicationProbe::Baseline, true);
    TestPublishedMeshRepairRefusal(registry, definitions.get(), 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-boundary-and-repair")
  {
    for (const auto mode : {MeshPublicationProbe::Recovery, MeshPublicationProbe::Eviction})
      TestReturnedMeshAdmissionRefusal(registry, definitions.get(), mode, true);
    const auto prefixes = TestPublishedMeshRepairRefusal(registry, definitions.get(), SIZE_MAX);
    for (size_t n = 0; n < prefixes; ++n)
      TestPublishedMeshRepairRefusal(registry, definitions.get(), n);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--orphan-first-repair-baseline")
  {
    TestOrphanFirstMeshRepair(registry, definitions.get(), 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--orphan-first-repair")
  {
    const auto prefixes = TestOrphanFirstMeshRepair(registry, definitions.get(), SIZE_MAX);
    for (size_t n = 0; n < prefixes; ++n)
      TestOrphanFirstMeshRepair(registry, definitions.get(), n);
    TestOrphanFirstMeshRepair(registry, definitions.get(), 0, false, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--enter-cpu-repair-baseline")
  {
    TestEnterRejectedCpuMeshRepair(registry, definitions.get(), 0, true, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--soft-defer-hold-baseline")
  {
    // The final allocation is the ordinary first-mesh notice.
    const auto prefixes = TestSoftDeferHoldAdmission(SIZE_MAX);
    Expect(prefixes > 0, "soft-defer baseline reaches the notice allocation");
    TestSoftDeferHoldAdmission(prefixes - 1, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--soft-defer-hold")
  {
    const auto prefixes = TestSoftDeferHoldAdmission(SIZE_MAX);
    for (size_t n = 0; n < prefixes; ++n)
      TestSoftDeferHoldAdmission(n);
    TestSoftDeferHoldTick(registry, definitions.get(), false);
    TestSoftDeferHoldTick(registry, definitions.get(), true);
    TestSoftDeferHoldCapacity();
    for (const auto probe : {SoftDeferResultProbe::Retry, SoftDeferResultProbe::Evict,
                             SoftDeferResultProbe::Capacity})
      TestEnterRejectedCpuMeshRepair(registry, definitions.get(), SIZE_MAX, false, false, false, probe);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--enter-cpu-repair")
  {
    for (bool follow_up : {false, true})
    {
      const auto prefixes = TestEnterRejectedCpuMeshRepair(
          registry, definitions.get(), SIZE_MAX, false, follow_up);
      for (size_t n = 0; n < prefixes; ++n)
        TestEnterRejectedCpuMeshRepair(registry, definitions.get(), n, false, follow_up);
    }
    TestEnterRejectedCpuMeshRepair(registry, definitions.get(), 0, false, false, true);
    TestEnterRejectedCpuMeshRepair(registry, definitions.get(), SIZE_MAX, false, true, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-publication-notice-baseline")
  {
    TestReturnedMeshAdmissionRefusal(registry, definitions.get(), MeshPublicationProbe::Baseline);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-publication-notice")
  {
    for (const auto mode : {MeshPublicationProbe::Recovery, MeshPublicationProbe::Eviction})
      TestReturnedMeshAdmissionRefusal(registry, definitions.get(), mode);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--cpu-mesh-handoff-baseline")
  {
    TestCpuMeshLifecycleHandoff(registry, definitions.get(), CpuMeshHandoff::Settings, 0, true);
    TestCpuMeshLifecycleHandoff(registry, definitions.get(), CpuMeshHandoff::ApplySettings, SIZE_MAX, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--cpu-mesh-handoff")
  {
    for (const auto mode : {CpuMeshHandoff::Settings, CpuMeshHandoff::CancelAll,
                            CpuMeshHandoff::CancelOutside, CpuMeshHandoff::ApplySettings,
                            CpuMeshHandoff::ApplyCancel, CpuMeshHandoff::LeaseBeforeDelivery})
    {
      const auto attempts = TestCpuMeshLifecycleHandoff(registry, definitions.get(), mode, SIZE_MAX);
      for (size_t n = 0; n < attempts; ++n)
        TestCpuMeshLifecycleHandoff(registry, definitions.get(), mode, n);
    }
    TestCpuMeshLifecycleHandoff(registry, definitions.get(), CpuMeshHandoff::CancelAll, 0, false, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-cancel-baseline")
  {
    PublishedLightRefusalProbe probe{1, false, true};
    probe.retirement = PublishedLightRetirement::CancelAll;
    TestPublishedLightRefreshLifecycle(registry, definitions.get(), probe);
    return 0;
  }
  if (argc == 2 && (std::string_view(argv[1]) == "--published-light-notification" ||
                   std::string_view(argv[1]) == "--published-light-notification-baseline"))
  {
    PublishedLightRefusalProbe probe{0, false};
    probe.baseline = std::string_view(argv[1]) == "--published-light-notification-baseline";
    for (const auto mode : {PublishedLightNotification::Recover,
                            PublishedLightNotification::Evict,
                            PublishedLightNotification::Supersede})
    {
      probe.notification = mode;
      TestPublishedLightRefreshLifecycle(registry, definitions.get(), probe);
      if (probe.baseline)
        break;
    }
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-cancel-refusal")
  {
    const auto exercise = [&](size_t cutoff, PublishedLightRetirement mode, bool evict = false)
    {
      PublishedLightRefusalProbe probe{cutoff, false};
      probe.retirement = mode;
      probe.evict = evict;
      return TestPublishedLightRefreshLifecycle(registry, definitions.get(), probe);
    };
    for (const auto mode : {PublishedLightRetirement::CancelAll,
                            PublishedLightRetirement::OutsideLease,
                            PublishedLightRetirement::RemoveBinding,
                            PublishedLightRetirement::FlatSettings,
                            PublishedLightRetirement::FromRefreshCallback})
    {
      const auto attempts = exercise(SIZE_MAX, mode);
      for (size_t cutoff = 0; cutoff < attempts; ++cutoff)
        exercise(cutoff, mode);
    }
    exercise(0, PublishedLightRetirement::CancelAll, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-refusal-baseline")
  {
    TestPublishedLightRefreshLifecycle(registry, definitions.get(), PublishedLightRefusalProbe{0, false, true});
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-refusal")
  {
    std::cout << std::unitbuf;
    for (const bool after_refresh : {false, true})
    {
      const auto attempts = TestPublishedLightRefreshLifecycle(
          registry, definitions.get(), PublishedLightRefusalProbe{SIZE_MAX, after_refresh});
      for (size_t cutoff = 0; cutoff < attempts; ++cutoff)
        TestPublishedLightRefreshLifecycle(registry, definitions.get(), PublishedLightRefusalProbe{cutoff, after_refresh});
    }
    TestPublishedLightRefreshLifecycle(registry, definitions.get(), PublishedLightRefusalProbe{0, false, false, true});
    const auto admissions = TestPublishedLightRefreshLifecycle(
        registry, definitions.get(), PublishedLightRefusalProbe{SIZE_MAX, false, false, false, true});
    for (size_t cutoff = 0; cutoff < admissions; ++cutoff)
      TestPublishedLightRefreshLifecycle(registry, definitions.get(),
                                         PublishedLightRefusalProbe{cutoff, false, false, false, true});
    TestPublishedLightRefreshFairness(registry, definitions.get(), true);
    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--ready-field-refusal")
  {
    TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false,
                                     false, false, false, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--sync-mesh-delivery-refusal")
  {
    TestSynchronousMeshDeliveryRefusal(registry, definitions.get());
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--sync-mesh-dirty-progress")
  {
    TestSynchronousDirtyMeshProgress(registry, definitions.get());
    return 0;
  }
  if ((argc == 2 || argc == 3) && std::string_view(argv[1]) == "--sync-mesh-build-refusal")
  {
    TestSynchronousMeshBuildRefusal(registry, definitions.get(),
                                   argc == 3 ? std::optional<size_t>(std::stoull(argv[2])) : std::nullopt);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--cold-sync-mesh-admission-refusal")
  {
    TestColdSynchronousMeshAdmissionRefusal(registry, definitions.get());
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-policy-refusal-baseline")
  {
    TestCapturePolicyTransitionRefusal(registry, true, 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-policy-refusal")
  {
    for (const bool toward_physical : {false, true})
    for (const bool with_worker : {false, true})
    {
      const auto allocations = TestCapturePolicyTransitionRefusal(registry, toward_physical, SIZE_MAX, false, with_worker);
      for (size_t i = 0; i < allocations; ++i)
        TestCapturePolicyTransitionRefusal(registry, toward_physical, i, false, with_worker);
      std::cout << "capture_policy_transition toward_physical=" << toward_physical
                << " worker=" << with_worker << " refusal_cutoffs=" << allocations << '\n';
    }
    return 0;
  }
  if (argc == 2 && (std::string_view(argv[1]) == "--synchronous-baked-legacy-refusal" ||
                    std::string_view(argv[1]) == "--synchronous-baked-legacy-baseline"))
  {
    const bool baseline = std::string_view(argv[1]) == "--synchronous-baked-legacy-baseline";
    TestSynchronousBakedAndLegacyRefusal(registry, baseline);
    if (!baseline)
    {
      TestColdBakedAndLegacyAdmissionRefusal(registry);
      TestSynchronousBakedFollowUpRefusal(registry);
    }
    return 0;
  }
  if (argc == 3 && std::string_view(argv[1]) == "--mesh-overflow-allocation")
  {
    TestMeshWorkerOverflow(registry, definitions.get(), std::stoull(argv[2]), true, false);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-overflow-refusal")
  {
    for (const bool bounded : {true, false})
    {
      const auto attempts = TestMeshWorkerOverflow(registry, definitions.get(), SIZE_MAX, bounded, true);
      for (std::size_t i = 0; i < attempts; ++i)
        TestMeshWorkerOverflow(registry, definitions.get(), i, bounded, true);
    }
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-dispatch-bound")
    return TestMeshDispatchBound(registry);
  if (argc == 2 && std::string_view(argv[1]) == "--ghost-prune-bound")
    return TestGhostPruneBound();
  if (argc == 3 && std::string_view(argv[1]) == "--mesh-dirty-handoff-one")
  {
    TestMeshDirtyHandoff(registry, false, std::stoull(argv[2]));
    return 0;
  }
  if (argc == 3 && std::string_view(argv[1]) == "--stale-mesh-dirty-handoff-one")
  {
    TestStaleMeshDirtyHandoff(registry, definitions.get(), false, std::stoull(argv[2]));
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--stale-mesh-dirty-handoff")
  {
    const auto drain_requests = TestStaleMeshDirtyHandoff(registry, definitions.get(), false, SIZE_MAX);
    Expect(drain_requests > 0, "observe allocations during stale mesh handoff");
    for (std::size_t i = 0; i < drain_requests; ++i)
      TestStaleMeshDirtyHandoff(registry, definitions.get(), false, i);
    const auto emerge_requests = TestStaleMeshDirtyHandoff(registry, definitions.get(), true, SIZE_MAX);
    Expect(emerge_requests >= drain_requests, "emerge includes stale mesh handoff allocations");
    for (std::size_t i = 0; i < emerge_requests; ++i)
      TestStaleMeshDirtyHandoff(registry, definitions.get(), true, i, drain_requests);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-dirty-handoff")
  {
    TestDirtyLaneAllocationRefusal();
    const auto handoff_requests = TestMeshDirtyHandoff(registry, false, SIZE_MAX);
    for (std::size_t i = 0; i < handoff_requests; ++i)
      TestMeshDirtyHandoff(registry, false, i);
    const auto emerge_requests = TestMeshDirtyHandoff(registry, true, SIZE_MAX);
    Expect(emerge_requests > handoff_requests, "emerge observes the post-handoff revisit sample");
    for (std::size_t i = 0; i < emerge_requests; ++i)
      TestMeshDirtyHandoff(registry, true, i, handoff_requests);
    return 0;
  }

  cutum::UBlockWorld world;
  world.SetFluidDefinitions(definitions.get());

  if(argc==3 && std::string(argv[1])=="--catalog-publication-roots"){
    TestCatalogPublicationRoots(argv[2],false);return 0;
  }

#if defined(SECTION_LIGHT_BINDING_DRIVER)
  const bool gles_visibility_driver =
      argc == 2 && std::string(argv[1]) == "--face-visibility-gles-driver";
  const bool gles_cross_driver =
      argc == 2 && std::string(argv[1]) == "--cross-light-gles-driver";
  const bool gles_context = gles_visibility_driver || gles_cross_driver;
  const bool visibility_driver =
      gles_visibility_driver ||
      (argc == 2 && std::string(argv[1]) == "--face-visibility-driver");
  const bool packed_settings_baseline =
      argc == 2 && std::string_view(argv[1]) == "--packed-settings-baseline";
  const bool packed_settings_driver =
      argc == 2 && std::string_view(argv[1]) == "--packed-settings-handoff-driver";
  const bool packed_boundary_driver =
      argc == 2 && std::string_view(argv[1]) == "--packed-boundary-notice-driver";
  const bool packed_parked_repair =
      argc == 2 && (std::string_view(argv[1]) == "--packed-parked-repair-baseline" ||
                    std::string_view(argv[1]) == "--packed-parked-repair-driver");
  const bool packed_first_reject =
      argc == 2 && (std::string_view(argv[1]) == "--packed-first-reject-baseline" ||
                    std::string_view(argv[1]) == "--packed-first-reject-driver");
  const bool packed_stale_dark =
      argc == 2 && (std::string_view(argv[1]) == "--packed-stale-dark-baseline" ||
                    std::string_view(argv[1]) == "--packed-stale-dark-driver");
  const bool packed_expired_lit =
      argc == 2 && (std::string_view(argv[1]) == "--packed-expired-lit-baseline" ||
                    std::string_view(argv[1]) == "--packed-expired-lit-driver");
  const bool packed_live_lit =
      argc == 2 && (std::string_view(argv[1]) == "--packed-live-lit-baseline" ||
                    std::string_view(argv[1]) == "--packed-live-lit-driver");
  const bool packed_publication_driver = packed_boundary_driver ||
      (argc == 2 && std::string_view(argv[1]) == "--packed-publication-notice-driver");
  const bool packed_lifecycle_driver = packed_settings_baseline || packed_settings_driver ||
      packed_publication_driver || packed_parked_repair || packed_first_reject || packed_stale_dark ||
      packed_expired_lit || packed_live_lit ||
      (argc == 2 && std::string_view(argv[1]) == "--gpu-geometry-light-lifecycle-driver");
  const bool catalog_roots_driver=argc==3 && std::string(argv[1])=="--catalog-publication-roots-driver";
  const bool detach_gpu_texture = argc == 3 && std::string(argv[1]) == "--windows-gpu-memory-detach";
  const bool gpu_memory_driver = detach_gpu_texture || (argc == 3 && std::string(argv[1]) == "--windows-gpu-memory");
  const bool terrain_buffers_driver = argc == 3 && std::string(argv[1]) == "--terrain-gpu-buffers";
  const bool legacy_face_storage_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-legacy-face-storage-driver";
  const bool cache_fallback_delivery_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-cache-fallback-delivery-driver";
  const bool packed_kick_storage_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-kick-storage-driver";
  const bool packed_sync_finish_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-sync-finish-driver";
  const bool packed_histogram_range_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-histogram-range-driver";
  const bool packed_mutable_read_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-mutable-read-driver";
  const bool packed_active_worker_driver =
      argc == 3 && std::string_view(argv[1]) == "--gpu-packed-active-worker-driver";
  const bool packed_active_cohort_driver =
      argc == 3 && std::string_view(argv[1]) == "--gpu-packed-active-cohort-driver";
  const bool packed_stock_transient_driver =
      argc == 3 && std::string_view(argv[1]) == "--gpu-packed-stock-transient-driver";
  const bool packed_host_phase_histogram_driver =
      (argc == 2 || argc == 3) && std::string_view(argv[1]) == "--gpu-packed-host-phase-histogram-driver";
  const bool packed_host_phase_driver = packed_host_phase_histogram_driver ||
      ((argc == 2 || argc == 3) && std::string_view(argv[1]) == "--gpu-packed-host-phase-driver");
  const bool packed_async_range_driver = packed_histogram_range_driver ||
      (argc == 2 && std::string_view(argv[1]) == "--gpu-packed-async-range-driver");
  const bool light_binding_eviction_driver =
      argc == 2 && std::string_view(argv[1]) == "--light-binding-eviction-driver";
  if (catalog_roots_driver || visibility_driver || gles_cross_driver || packed_lifecycle_driver || gpu_memory_driver ||
      terrain_buffers_driver || legacy_face_storage_driver || cache_fallback_delivery_driver ||
      packed_kick_storage_driver || packed_sync_finish_driver || packed_async_range_driver || packed_mutable_read_driver ||
      packed_host_phase_driver || packed_active_worker_driver || packed_active_cohort_driver ||
      packed_stock_transient_driver ||
      light_binding_eviction_driver ||
      (argc == 2 && std::string(argv[1]) == "--light-binding-driver"))
  {
    const auto cold_gpu_memory = gpu_memory_driver ? cutum::ReadWindowsMemoryCheckpoint() : cutum::WindowsMemoryCheckpoint{};
    if (gpu_memory_driver && !cold_gpu_memory.driver.apiAvailable)
      return 77;
    const bool needs_gl43 =
        (visibility_driver && !gles_visibility_driver) ||
        packed_lifecycle_driver || terrain_buffers_driver || legacy_face_storage_driver ||
        cache_fallback_delivery_driver || packed_kick_storage_driver || packed_sync_finish_driver ||
        packed_async_range_driver || packed_mutable_read_driver || packed_host_phase_driver ||
        packed_active_worker_driver || packed_active_cohort_driver || packed_stock_transient_driver;
    const bool needs_compute =
        visibility_driver || packed_lifecycle_driver || legacy_face_storage_driver ||
        cache_fallback_delivery_driver || packed_kick_storage_driver || packed_sync_finish_driver ||
        packed_async_range_driver || packed_mutable_read_driver || packed_host_phase_driver ||
        packed_active_worker_driver || packed_active_cohort_driver || packed_stock_transient_driver;
    cutum::test::UScopedHeadlessGlContext gl;
    if (!gl.Init({needs_gl43 ? 4 : 3, gles_context ? 1 : 3, gles_context,
                  needs_compute, 32, 32, -1, -1, "Certified render light test"}))
      return 77;
    auto *window = gl.GetWindow();
    std::cout << "GPU: " << glGetString(GL_RENDERER)
              << " GL: " << glGetString(GL_VERSION) << '\n';
    if (legacy_face_storage_driver)
    {
      cutum::gpu_legacy_face_fixture::Run(Expect);
      return 0;
    }
    if (cache_fallback_delivery_driver)
    {
      TestGpuCacheFallbackDelivery(registry, definitions.get());
      return 0;
    }
    if (packed_kick_storage_driver)
    {
      cutum::gpu_packed_kick_fixture::Run(Expect, registry);
      return 0;
    }
    if (packed_sync_finish_driver)
    {
      cutum::gpu_packed_sync_finish_fixture::Run(Expect, registry);
      return 0;
    }
    if (packed_async_range_driver)
    {
      if (packed_histogram_range_driver)
      {
        const auto *sort = std::getenv("CUBATARIUM_GPU_OPAQUE_SORT");
        Expect(sort && std::string_view(sort) == "1",
               "the histogram driver requires CUBATARIUM_GPU_OPAQUE_SORT=1 before Finish");
      }
      cutum::gpu_packed_async_range_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), packed_histogram_range_driver);
      return 0;
    }
    if (packed_stock_transient_driver)
    {
      cutum::gpu_packed_stock_transient_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), argv[2]);
      return 0;
    }
    if (packed_active_cohort_driver)
    {
      cutum::gpu_packed_active_cohort_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), argv[2]);
      return 0;
    }
    if (packed_active_worker_driver)
    {
      cutum::gpu_packed_active_worker_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), argv[2]);
      return 0;
    }
    if (packed_host_phase_driver)
    {
      cutum::gpu_packed_host_phase_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), packed_host_phase_histogram_driver,
          argc == 3 ? std::filesystem::path(argv[2]) : std::filesystem::path{});
      return 0;
    }
    if (packed_mutable_read_driver)
    {
      cutum::gpu_packed_mutable_read_fixture::Run(Expect, registry);
      cutum::gpu_packed_mutable_read_fixture::RunCacheControls<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings());
      return 0;
    }
    if (terrain_buffers_driver)
    {
      TestTerrainGpuBuffers(argv[2]);
      return 0;
    }
#if CUTUM_WINDOWS_GPU_MEMORY_API
    if (gpu_memory_driver)
    {
      try
      {
        return cutum::windows_gpu_memory_fixture::Run(gl.DetachWindow(), argv[2], cold_gpu_memory, detach_gpu_texture);
      }
      catch (const std::exception &error)
      {
        std::cerr << "GPU memory fixture: " << error.what() << std::endl;
        return 1;
      }
    }
#endif
    if(catalog_roots_driver){
      TestCatalogPublicationRoots(argv[2],true);
      Expect(glGetError()==GL_NO_ERROR,"real catalog root GL lifecycle leaves no error");
      return 0;
    }
    if (packed_lifecycle_driver)
    {
      if (packed_first_reject || packed_stale_dark || packed_expired_lit || packed_live_lit)
      {
        const std::string_view command = argv[1];
        const bool original = command == "--packed-first-reject-baseline" ||
                              command == "--packed-stale-dark-baseline" ||
                              command == "--packed-expired-lit-baseline" ||
                              command == "--packed-live-lit-baseline";
        const auto path = packed_live_lit ? PackedRejectionPath::LiveLit :
                          packed_expired_lit ? PackedRejectionPath::ExpiredLit :
                          packed_stale_dark ? PackedRejectionPath::StaleDark : PackedRejectionPath::First;
        if (original)
          TestPackedPublicationRejection(registry, definitions.get(), path, 0, true);
        else
        {
          const auto prefixes = TestPackedPublicationRejection(
              registry, definitions.get(), path, SIZE_MAX);
          Expect(prefixes > 0, "the fresh retry admission needs backing storage");
          for (size_t n = 0; n < prefixes; ++n)
            TestPackedPublicationRejection(registry, definitions.get(), path, n);
          TestPackedPublicationRejection(registry, definitions.get(), path, 0, false, true);
          if (packed_expired_lit)
          {
            Expect(prefixes > 1, "repair admission allocates after the face-debt delivery");
            TestPackedPublicationRejection(registry, definitions.get(), path, 1, false, true);
          }
          if (packed_stale_dark)
          {
            const auto queued_prefixes = TestPackedPublicationRejection(
                registry, definitions.get(), PackedRejectionPath::StaleDarkWithDirty, SIZE_MAX);
            Expect(queued_prefixes > 0, "the follow-up with existing Dirty needs backing storage");
            for (size_t n = 0; n < queued_prefixes; ++n)
              TestPackedPublicationRejection(registry, definitions.get(), PackedRejectionPath::StaleDarkWithDirty, n);
          }
        }
        Expect(glGetError() == GL_NO_ERROR, "packed rejection leaves no GL errors");
        return 0;
      }
      if (packed_parked_repair)
      {
        TestGpuEnqueueQuotaLifetime(registry, definitions.get(), argv[1]);
        Expect(glGetError() == GL_NO_ERROR, "packed repair leaves no GL errors");
        return 0;
      }
      if (packed_publication_driver)
      {
        for (const auto mode : {MeshPublicationProbe::Recovery, MeshPublicationProbe::Eviction})
          TestPackedDeliveryAllocationRefusal(registry, definitions.get(), false, mode,
                                               packed_boundary_driver);
        Expect(glGetError() == GL_NO_ERROR, "packed notification check has no GL errors");
        return 0;
      }
      if (packed_settings_baseline)
      {
        TestPackedSettingsHandoff(registry, definitions.get(), PackedSettingsPhase::Queued, SIZE_MAX, true);
        return 0;
      }
      if (packed_settings_driver)
      {
        std::cout << std::unitbuf;
        for (const auto phase : {PackedSettingsPhase::Queued, PackedSettingsPhase::Dispatched,
                                 PackedSettingsPhase::Kicked, PackedSettingsPhase::Held,
                                 PackedSettingsPhase::AwaitingLight, PackedSettingsPhase::Applying})
        {
          const auto cutoffs = TestPackedSettingsHandoff(registry, definitions.get(), phase, SIZE_MAX);
          Expect(cutoffs > 0, "packed handoff requests successor backing");
          for (size_t cutoff = 0; cutoff < cutoffs; ++cutoff)
            TestPackedSettingsHandoff(registry, definitions.get(), phase, cutoff);
          std::cout << "packed_settings_handoff phase=" << static_cast<int>(phase)
                    << " refusal_cutoffs=" << cutoffs << '\n';
        }
        TestPackedSettingsHandoff(registry, definitions.get(), PackedSettingsPhase::Kicked, 0, false, true);
        TestPackedSettingsHandoff(registry, definitions.get(), PackedSettingsPhase::Held, 0, false, true);
        TestOldGpuNewCpuOwner(registry, definitions.get(), true);
        return 0;
      }
      TestPhysicalGeometryCapture(registry, definitions.get(), true);
      TestPackedSectionReplacement(registry, definitions.get());
      TestGpuStagingSlotOwnership();
      TestGpuReadbackOwnership();
      TestGpuTicketStorageReplacement(registry, definitions.get());
      TestGpuCapturePolicyTransitions(registry, definitions.get());
      TestPackedDeliveryAllocationRefusal(registry, definitions.get());
      TestPackedDeliveryAllocationRefusal(registry, definitions.get(), true);
      TestPackedGeometryWaitsForPhysicalLight(registry, definitions.get());
      Expect(glGetError() == GL_NO_ERROR, "packed lifecycle has no GL errors");
      std::cout << "gpu_geometry_light_lifecycle_driver_test: PASS\n";
      return 0;
    }
    TestShaderProgramFailureAtomicity(gles_context);
    TestProductionGreedyPrograms(gles_context,
                                 visibility_driver && !gles_visibility_driver);
    TestSurfacePhysicalField(registry, definitions.get(), gles_context, false);
    TestSurfacePhysicalField(registry, definitions.get(), gles_context, false,
                             true);
    if (visibility_driver && !gles_visibility_driver)
    {
      TestMdiLightDrawTable();
      TestSurfacePhysicalField(registry, definitions.get(), false, false, false,
                               true);
      TestSurfacePhysicalField(registry, definitions.get(), false, true);
    }
    if (light_binding_eviction_driver)
      TestEvictedLightBindingReuse(registry, definitions.get());
    else if (visibility_driver)
      TestMaterialVisibilityParity(registry, definitions.get(), true,
                                   gles_visibility_driver);
    else if (gles_cross_driver)
    {
      cutum::UShaderProgram handle_probe;
      InitCrossHandleProbe(handle_probe, true);
      TestCrossLightArtifactTransport(registry, definitions.get(),
                                      handle_probe.GetProgramID(), true);
      TestCrossPassFailureAtomicity(registry, definitions.get(),
                                    handle_probe.GetProgramID());
      TestCrossCanonicalDark(registry, definitions.get(), true);
    }
    else
    {
      TestNoDrawPhysicalResourceAdmission(registry, definitions.get());
      TestCachedPreviewAfterProofOnlyCompletion(registry, definitions.get());
      TestCertifiedGeometrySurvivesInflightLight(registry, definitions.get(),
                                                 true);
      TestPublishedLightRefreshLifecycle(registry, definitions.get());
      TestPublishedLightRefreshFairness(registry, definitions.get());
      TestGeometryWaitsForPhysicalLight(registry, definitions.get(), true);
      TestGeometryWaitsForPhysicalLight(registry, definitions.get(), true,
                                        true);
      TestFirstComputedLightPublication(registry, definitions.get(), true);
      TestEvictedLightBindingReuse(registry, definitions.get());
      TestOrderedFieldBindings(registry, definitions.get());
      cutum::UShaderProgram handle_probe;
      InitCrossHandleProbe(handle_probe, false);
      TestCrossLightArtifactTransport(registry, definitions.get(),
                                      handle_probe.GetProgramID(), false);
      TestCrossPassFailureAtomicity(registry, definitions.get(),
                                    handle_probe.GetProgramID());
      TestCrossCanonicalDark(registry, definitions.get(), false);
    }
    Expect(glGetError() == GL_NO_ERROR,
           "certified binding integration has no GL errors");
    if (light_binding_eviction_driver)
      return 0;
    if (visibility_driver)
    {
      std::cout << "gpu_material_visibility_driver_test: PASS (actual "
                   "production compute mask)\n";
      return 0;
    }
    std::cout << "section_render_light_bindings_driver_test: PASS "
                 "(physical proof/publication/resource lifetime; no world "
                 "shader acceptance)\n";
    return 0;
  }
#endif
  TestFluidMapMutationDelivery(registry, definitions.get());
  TestCooperativeFluidCache(registry, *definitions);
  TestCrossGrassVisibleWithFrustum(world, registry);
  TestCrossUnrelatedDemand(registry);
  TestCampfireStoneMesh(world, registry);
  TestGreedyAlphaCutoutIsMaterialScoped(world, registry);
  TestOverflowRetryWithNoDirtyAdmission(registry);
  TestGpuQueueAge();
  Expect(cutum::ChunkMeshCaptureAdmissionTestAccess::TestPriorLitClock(),
         "hold uses elapsed milliseconds and is retired with the owning geometry");
  TestNoSurfaceGeometryProof(registry, definitions.get());
  TestSecondPlaneGeometryParity(registry, definitions.get());
  TestDenseAirMeshCapture(registry);
  TestPhysicalCaptureOwnership(registry, definitions.get());
  TestMeshResultCaptureOwnership(registry, definitions.get());
  TestUnknownGeometryDefersPhysicalBuild(registry, definitions.get());
  TestNoSurfaceRepairStability(registry, definitions.get());
  TestEmptyPhysicalFluidPublication(registry, definitions.get());
  TestPhysicalGeometryCapture(registry, definitions.get());
  TestMaterialVisibilityParity(registry, definitions.get(), false);
  TestOccludedMeshDependencyRepair(registry);
  TestPublicationRefreshesDrawRefs(registry);
  TestNoDrawPhysicalResourceAdmission(registry, definitions.get());
  TestCachedPreviewAfterProofOnlyCompletion(registry, definitions.get());
  TestCaptureAndCpuCompletionOwners(registry, definitions.get());
  TestSelectiveMeshLeaseWorkerLifecycle(registry, definitions.get());
  TestMeshCompletedDrainStorage(registry, definitions.get());
  TestMeshDrainRetryTableGrowth(registry, definitions.get());
  TestMeshSameKeySupersession(registry, definitions.get());
  TestCancelledMeshRetryReceipts(registry, definitions.get());
  TestMeshCancellationStorage(registry, definitions.get());
  const bool same_frame_ok = TestSameFrameDirtyCoalescing(registry, definitions.get());
  const bool deferred_ok = TestDeferredRemeshRetirement(registry, definitions.get());
  const bool deferred_capacity_ok = TestDeferredRemeshCapacity(registry, definitions.get());
  Expect(TestDeferredRemeshCapacity(registry, definitions.get(), true),
         "all deferred requests publish after full rotation");
  const bool retry_raa_ok = TestRetryReceiptAndRealRaa(registry, definitions.get());
  TestOutsideRadiusCpuMeshLifetime(registry, definitions.get());
  Expect(same_frame_ok && deferred_ok && deferred_capacity_ok && retry_raa_ok, "dirty and deferred owners survive zero quota and retire on explicit removal/reset");
  const bool admission_owner_ok = TestMeshAdmissionOwnerLifetime(registry, definitions.get());
  const bool admission_debt_ok = TestCacheMeshAdmissionDebt(registry, definitions.get());
  Expect(TestCaptureStoreDemandLifetime(registry, definitions.get()), "capture store outcomes retain demand and publish current successor");
  Expect(admission_owner_ok && admission_debt_ok, "mesh admission rejects preserve credits owner and executable current debt");
  TestForgottenMeshJobLifetime(registry, definitions.get());
  TestCacheMeshRemovalLifetime(registry, definitions.get());
  TestCacheMeshRemovalLifetime(registry, definitions.get(), true);
  TestCacheMeshCancellationLifetime(registry, definitions.get());
  TestCertifiedGeometrySurvivesInflightLight(registry, definitions.get());
  TestScreenRayFirstPublication(registry, definitions.get());
  TestScreenRayFirstPublication(registry, definitions.get(), 1);
  TestScreenRayFirstPublication(registry, definitions.get(), 2);
  TestPublishedLightRefreshLifecycle(registry, definitions.get());
  TestPublishedLightRefreshFairness(registry, definitions.get());
  TestGeometryWaitsForPhysicalLight(registry, definitions.get());
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false, false,
                                    true);
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false, false,
                                    true, true);
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false, true);
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false,
                                   false, false, false, true);
  TestGeometryLightAdmissionRefusal(registry, definitions.get());
  TestReturnedMeshAdmissionRefusal(registry, definitions.get());
  TestSynchronousMeshDeliveryRefusal(registry, definitions.get());
  TestSynchronousMeshBuildRefusal(registry, definitions.get());
  TestColdSynchronousMeshAdmissionRefusal(registry, definitions.get());
  TestSynchronousBakedAndLegacyRefusal(registry, /*baseline=*/false);
  TestColdBakedAndLegacyAdmissionRefusal(registry);
  TestSynchronousBakedFollowUpRefusal(registry);
  TestGeometryLightQueueCapacity(registry, definitions.get());
  TestFirstComputedLightPublication(registry, definitions.get());
  TestCrossLightArtifactTransport(registry, definitions.get());
  TestWorldDemandIsolation();

  std::cout << kTestName << ": OK" << std::endl;
  return 0;
}
