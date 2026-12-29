#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace cutum
{

/// Documented upper bound for one async mesh result (vertex RAM).
constexpr std::size_t kEstimatedMeshResultBytesMax = 512 * 1024;

/// Documented estimate for one captured chunk snapshot (blocks + shell).
constexpr std::size_t kEstimatedChunkSnapshotBytes = 64 * 1024;

/// M12: byte-weighted pipeline credits (snapshot / result / GPU pending).
class UPipelineAdmission
{
public:
  static UPipelineAdmission &Get();

  /// Q7/M12: reserve-before-enqueue; callers must not allocate payload first.
  bool TryAcquireSnapshotBytes(std::size_t bytes);
  void ReleaseSnapshotBytes(std::size_t bytes);
  bool TryAcquireResultBytes(std::size_t bytes);
  void ReleaseResultBytes(std::size_t bytes);
  bool TryAcquireGpuPendingBytes(std::size_t bytes);
  void ReleaseGpuPendingBytes(std::size_t bytes);

  std::size_t SnapshotPendingBytes() const;
  std::size_t ResultPendingBytes() const;
  std::size_t GpuPendingBytes() const;

  void SetSnapshotCap(std::size_t cap)
  {
    SnapshotCap.store(cap, std::memory_order_release);
  }
  void SetResultCap(std::size_t cap)
  {
    ResultCap.store(cap, std::memory_order_release);
  }
  void SetGpuCap(std::size_t cap)
  {
    GpuCap.store(cap, std::memory_order_release);
  }

  /// Audit R12: shared concurrency envelope for mesh+relight+gen workers.
  /// Separate from byte caps; I/O and GPU byte slots remain independent.
  bool TryAcquireWorkSlot();
  void ReleaseWorkSlot();
  void SetWorkSlotCap(std::size_t cap)
  {
    WorkSlotCap.store(cap, std::memory_order_release);
  }
  std::size_t WorkSlotsInUse() const
  {
    return WorkSlotsPending.load(std::memory_order_relaxed);
  }

  struct ReservationSnapshot
  {
    std::size_t snapshot_bytes;
    std::size_t result_bytes;
    std::size_t gpu_pending_bytes;
    std::size_t work_slots;
    std::size_t snapshot_limit;
    std::size_t result_limit;
    std::size_t gpu_pending_limit;
    std::size_t work_slot_limit;
  };

  // For owner-thread checkpoints. Used counts and caps are independent atomic
  // reads safe to observe concurrently with active worker submissions.
  ReservationSnapshot ReadReservations() const
  {
    return {SnapshotPendingBytes(),
            ResultPendingBytes(),
            GpuPendingBytes(),
            WorkSlotsInUse(),
            SnapshotCap.load(std::memory_order_acquire),
            ResultCap.load(std::memory_order_acquire),
            GpuCap.load(std::memory_order_acquire),
            WorkSlotCap.load(std::memory_order_acquire)};
  }

private:
  std::atomic<std::size_t> SnapshotPending{0};
  std::atomic<std::size_t> ResultPending{0};
  std::atomic<std::size_t> GpuPending{0};
  std::atomic<std::size_t> WorkSlotsPending{0};
  std::atomic<std::size_t> SnapshotCap{96 * 1024 * 1024};
  std::atomic<std::size_t> ResultCap{128 * 1024 * 1024};
  std::atomic<std::size_t> GpuCap{256 * 1024 * 1024};
  std::atomic<std::size_t> WorkSlotCap{8};
};

enum class PipelineCreditKind : uint8_t
{
  Snapshot,
  Result,
  Gpu,
};

/// RAII credit guard — releases on all exit paths.
class UPipelineCreditGuard
{
public:
  UPipelineCreditGuard(PipelineCreditKind kind, std::size_t bytes,
                       bool acquired);
  ~UPipelineCreditGuard();
  UPipelineCreditGuard(const UPipelineCreditGuard &) = delete;
  UPipelineCreditGuard &operator=(const UPipelineCreditGuard &) = delete;
  UPipelineCreditGuard(UPipelineCreditGuard &&other) noexcept;
  UPipelineCreditGuard &operator=(UPipelineCreditGuard &&other) noexcept;

  bool Held() const { return IsHeld; }

private:
  void Release();

  PipelineCreditKind Kind{PipelineCreditKind::Snapshot};
  std::size_t Bytes{0};
  bool IsHeld{false};
};

} // namespace cutum
