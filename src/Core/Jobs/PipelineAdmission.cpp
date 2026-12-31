#include "Core/Jobs/PipelineAdmission.h"

#include <algorithm>

namespace cutum
{

namespace
{

bool TryAcquire(std::atomic<std::size_t> &pending, std::size_t cap,
                std::size_t bytes)
{
  if (bytes == 0)
  {
    return true;
  }
  std::size_t cur = pending.load(std::memory_order_relaxed);
  while (cur <= cap && bytes <= cap - cur)
  {
    if (pending.compare_exchange_weak(cur, cur + bytes,
                                      std::memory_order_acq_rel,
                                      std::memory_order_relaxed))
    {
      return true;
    }
  }
  return false;
}

void Release(std::atomic<std::size_t> &pending, std::size_t bytes)
{
  if (bytes == 0)
  {
    return;
  }
  std::size_t cur = pending.load(std::memory_order_relaxed);
  while (!pending.compare_exchange_weak(cur, cur >= bytes ? cur - bytes : 0,
                                        std::memory_order_acq_rel,
                                        std::memory_order_relaxed))
  {
  }
}

} // namespace

UPipelineAdmission &UPipelineAdmission::Get()
{
  static UPipelineAdmission instance;
  return instance;
}

bool UPipelineAdmission::TryAcquireSnapshotBytes(const std::size_t bytes)
{
  return TryAcquire(SnapshotPending,
                    SnapshotCap.load(std::memory_order_acquire), bytes);
}

void UPipelineAdmission::ReleaseSnapshotBytes(const std::size_t bytes)
{
  Release(SnapshotPending, bytes);
}

bool UPipelineAdmission::TryAcquireResultBytes(const std::size_t bytes)
{
  return TryAcquire(ResultPending, ResultCap.load(std::memory_order_acquire),
                    bytes);
}

void UPipelineAdmission::ReleaseResultBytes(const std::size_t bytes)
{
  Release(ResultPending, bytes);
}

bool UPipelineAdmission::TryAcquireGpuPendingBytes(const std::size_t bytes)
{
  return TryAcquire(GpuPending, GpuCap.load(std::memory_order_acquire), bytes);
}

void UPipelineAdmission::ReleaseGpuPendingBytes(const std::size_t bytes)
{
  Release(GpuPending, bytes);
}

std::size_t UPipelineAdmission::SnapshotPendingBytes() const
{
  return SnapshotPending.load(std::memory_order_relaxed);
}

std::size_t UPipelineAdmission::ResultPendingBytes() const
{
  return ResultPending.load(std::memory_order_relaxed);
}

std::size_t UPipelineAdmission::GpuPendingBytes() const
{
  return GpuPending.load(std::memory_order_relaxed);
}

bool UPipelineAdmission::TryAcquireWorkSlot()
{
  return TryAcquire(WorkSlotsPending,
                    WorkSlotCap.load(std::memory_order_acquire), 1);
}

void UPipelineAdmission::ReleaseWorkSlot()
{
  Release(WorkSlotsPending, 1);
}

UPipelineCreditGuard::UPipelineCreditGuard(const PipelineCreditKind kind,
                                           const std::size_t bytes,
                                           const bool acquired)
    : Kind(kind), Bytes(bytes), IsHeld(acquired && bytes > 0)
{
}

UPipelineCreditGuard::~UPipelineCreditGuard() { Release(); }

UPipelineCreditGuard::UPipelineCreditGuard(
    UPipelineCreditGuard &&other) noexcept
    : Kind(other.Kind), Bytes(other.Bytes), IsHeld(other.IsHeld)
{
  other.IsHeld = false;
  other.Bytes = 0;
}

UPipelineCreditGuard &
UPipelineCreditGuard::operator=(UPipelineCreditGuard &&other) noexcept
{
  if (this != &other)
  {
    Release();
    Kind = other.Kind;
    Bytes = other.Bytes;
    IsHeld = other.IsHeld;
    other.IsHeld = false;
    other.Bytes = 0;
  }
  return *this;
}

void UPipelineCreditGuard::Release()
{
  if (!IsHeld)
  {
    return;
  }
  auto &adm = UPipelineAdmission::Get();
  switch (Kind)
  {
  case PipelineCreditKind::Snapshot:
    adm.ReleaseSnapshotBytes(Bytes);
    break;
  case PipelineCreditKind::Result:
    adm.ReleaseResultBytes(Bytes);
    break;
  case PipelineCreditKind::Gpu:
    adm.ReleaseGpuPendingBytes(Bytes);
    break;
  }
  IsHeld = false;
  Bytes = 0;
}

} // namespace cutum
