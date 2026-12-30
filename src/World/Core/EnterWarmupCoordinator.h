#pragma once

namespace cutum
{

class UWorld;

/// Facade coordinating Enter-game visual/lit warmup, required enter
/// presentation validation, and spawn-ring readiness on behalf of UWorld.
class UEnterWarmupCoordinator
{
public:
  static void PrepareEnterGameSession(UWorld &world);
  static bool DrainEnterGameMeshWarmup(UWorld &world, int budget);
  static int MarkEnterMissingMeshesDirty(UWorld &world);
  static bool IsSpawnMeshRingReady(const UWorld &world);
  static bool NeedsEnterGameVisualWarmup(const UWorld &world);
  static bool ValidateRequiredEnterPresentation(UWorld &world,
                                                double elapsed_ms);
  static int TickEnterFovLitPass(UWorld &world, int capture_budget = -1);
  static bool IsEnterVisibilityReady(const UWorld &world);
  static bool IsEnterUnderfeetPresentReady(const UWorld &world);
  static bool IsCreateSpawnWarmupSettled(const UWorld &world);
  static bool IsEnterStreamingWarmupSettled(const UWorld &world);
};

} // namespace cutum
