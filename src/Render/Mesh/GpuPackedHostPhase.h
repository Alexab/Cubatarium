#pragma once

#include "Core/Memory/NameStorageSource.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace cutum
{
class UAsyncMeshBuilder;
struct ChunkMeshSnapshot;
struct MeshBuildResult;
}

namespace cutum::packed_host_phase
{
enum class Point { KickBefore, KickAfter, FinishBefore, FinishAfter, Delivery };
enum class RangeKind { None, Ordinary, Histogram };
enum class Outcome { Pending, Ready, RingFull, AllocationDeferred, Failed };
enum class PaletteOwner { Outside, Pending, Delivery };

struct Palette
{
  uintptr_t id{};
  size_t bytes{}, capacity{};
  int index{-1};
  uint64_t generation{};
  PaletteOwner owner{};
};

struct Pipeline
{
  uintptr_t identity{}, context{}, storage{}, staging_allocator{};
  NameStorageEnvelope scratch;
  std::array<uint64_t, 8> leases{};
};

struct PacketChildren
{
  size_t bytes{}, cross_entries{}, cross_bytes{};
  Palette palette;
  uintptr_t result_credit_id{}, gpu_credit_id{};
  size_t result_credit_bytes{}, gpu_credit_bytes{};
};

struct Sample
{
  Point point{};
  RangeKind range_kind{};
  Outcome outcome{};
  Pipeline pipeline;
  uintptr_t cache{};
  uint64_t world_epoch{}, frame{}, job{}, capture_generation{};
  uintptr_t staging_storage{};
  int staging_index{-1};
  uint64_t staging_generation{};
  Palette candidate;
  std::array<Palette, 8> cache_palettes{};
  size_t range_capacity{};
  NameStorageEnvelope published, awaiting, returned, synchronous_delivery,
                      packed_delivery, gpu_pending, capture_cache, local_packet;
  PacketChildren owner_children, delivery_children;
  uintptr_t delivery_owner{};
  size_t gpu_pending_count{}, gpu_pending_queue_bytes{}, delivery_range_bytes{};
  bool has_local_packet{};
  uintptr_t local_cross_owner{}, local_result_credit{}, local_gpu_credit{};
  size_t local_cross_bytes{}, local_cross_entries{}, local_credit_bytes{};
  uintptr_t worker{};
  size_t worker_in_flight{}, worker_completed{}, worker_task_bytes{},
         worker_job_bytes{}, worker_retry_bytes{};
  NameStorageEnvelope worker_slots, worker_ready, worker_inactive, worker_task_allocator;
  uintptr_t range_id{};
  NameStorageEnvelope range;
  uintptr_t published_range_id{};
  NameStorageEnvelope published_range;
};

using Sink = void (*)(void *, const Sample &) noexcept;

// An explicitly installed render-thread observer owns all records and all
// output. It must only copy this fixed-size sample while an operation is live.
inline thread_local Sink Observe = nullptr;
inline thread_local void *Context = nullptr;

using StockCpuWorkerSink = void (*)(const UAsyncMeshBuilder &, const ChunkMeshSnapshot &,
                                    const MeshBuildResult &) noexcept;
// Test-only rendezvous. The callback runs on the owning worker, and only for
// explicit stock CPU work. The installer joins that worker before retiring
// any state the callback borrows.
inline std::atomic<StockCpuWorkerSink> ObserveStockCpuWorker{nullptr};
} // namespace cutum::packed_host_phase
