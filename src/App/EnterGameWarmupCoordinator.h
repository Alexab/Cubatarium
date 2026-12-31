#ifndef ENTER_GAME_WARMUP_COORDINATOR_H
#define ENTER_GAME_WARMUP_COORDINATOR_H

namespace cutum
{

class UWorld;
class UGeometryEngine;
class UWorldOperationRunner;
class ULatestProgressSink;

/// Coordinates enter-game GPU warmup ticks and the first-paint presentation
/// barrier during AppState::Loading (extracted from UApplication).
class UEnterGameWarmupCoordinator
{
public:
  void ResetFirstPaintBarrier() noexcept;
  bool IsPendingFirstWorldPaint() const noexcept
  {
    return PendingFirstWorldPaint;
  }

  void ArmFirstPaintBarrier(UWorld &world);
  void TickFirstPaintBarrier(UWorld &world, ULatestProgressSink &progressSink,
                             double dt);
  bool TryCompleteFirstPaintBeforeRender(UWorld &world,
                                         UGeometryEngine &geometry);

  void TickEnterGameGpuWarmup(UWorld &world, UGeometryEngine *geometry,
                              UWorldOperationRunner &runner,
                              ULatestProgressSink &progressSink, double dt);

private:
  bool PendingFirstWorldPaint{false};
  double FirstWorldPaintWaitMs{0.0};
  double LastFirstPaintProgressMs{-1000.0};
  unsigned FirstWorldPaintRepairFrames{0};
  int FirstPaintPeakDebt{0};
  float FirstPaintDisplayProgress{0.0f};
};

} // namespace cutum

#endif // ENTER_GAME_WARMUP_COORDINATOR_H
