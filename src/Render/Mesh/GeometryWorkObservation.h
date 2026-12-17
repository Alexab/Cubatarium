#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>

namespace cutum
{
class UGeometryWorkObservationScope;

/// Optional scalar observation of actual geometry submission and storage edges.
/// No job, mesh, world, GPU object or history is retained. Ordinary work takes
/// one null-pointer load. A test must quiesce its workers at window boundaries.
class GeometryWorkObservation
{
public:
  struct Counts
  {
    uint64_t MeshSubmitAttempts{}, MeshAccepted{}, MeshWorkerStarts{}, CpuMeshBuilds{};
    uint64_t GpuGeometryDispatches{}, PoolAllocationAttempts{};
    uint64_t VertexWriteCalls{}, VertexWriteBytes{}, IndexWriteCalls{}, IndexWriteBytes{};
    uint64_t GeometryCopyCalls{}, GeometryCopyBytes{};
  };
  Counts Snapshot() const noexcept
  {
    const auto get = [&](size_t i) { return Values[i].load(std::memory_order_relaxed); };
    return {get(0), get(1), get(2), get(3), get(4), get(5),
            get(6), get(7), get(8), get(9), get(10), get(11)};
  }
  static void NoteMeshSubmit() noexcept { Add(0); }
  static void NoteMeshAccepted() noexcept { Add(1); }
  static void NoteMeshWorkerStart() noexcept { Add(2); }
  static void NoteCpuMeshBuild() noexcept { Add(3); }
  static void NoteGpuGeometryDispatch() noexcept { Add(4); }
  static void NotePoolAllocation() noexcept { Add(5); }
  static void NoteVertexWrite(size_t bytes) noexcept { Add(6, 7, bytes); }
  static void NoteIndexWrite(size_t bytes) noexcept { Add(8, 9, bytes); }
  static void NoteGeometryCopy(size_t bytes) noexcept { Add(10, 11, bytes); }

private:
  friend class UGeometryWorkObservationScope;
  std::array<std::atomic<uint64_t>, 12> Values{};
  static inline std::atomic<GeometryWorkObservation *> Active{};
  static inline std::atomic<uint64_t> Readers{};
  static void Add(size_t event, size_t bytesEvent = 12, size_t bytes = 0) noexcept
  {
    auto *owner = Active.load(std::memory_order_acquire);
    if (!owner) return;
    Readers.fetch_add(1, std::memory_order_seq_cst);
    // The second check protects an unwinding owner even if an abandoned worker
    // raced its first pointer load. The scope cannot finish while a reader uses it.
    if (Active.load(std::memory_order_seq_cst) == owner)
    {
      owner->Values[event].fetch_add(1, std::memory_order_relaxed);
      if (bytesEvent < 12) owner->Values[bytesEvent].fetch_add(bytes, std::memory_order_relaxed);
    }
    Readers.fetch_sub(1, std::memory_order_seq_cst);
  }
};

class UGeometryWorkObservationScope
{
public:
  explicit UGeometryWorkObservationScope(GeometryWorkObservation &owner) noexcept
      : Previous(GeometryWorkObservation::Active.exchange(&owner, std::memory_order_seq_cst)) {}
  ~UGeometryWorkObservationScope()
  {
    GeometryWorkObservation::Active.store(Previous, std::memory_order_seq_cst);
    while (GeometryWorkObservation::Readers.load(std::memory_order_seq_cst)) std::this_thread::yield();
  }
  UGeometryWorkObservationScope(const UGeometryWorkObservationScope &) = delete;
  UGeometryWorkObservationScope &operator=(const UGeometryWorkObservationScope &) = delete;
private:
  GeometryWorkObservation *Previous{};
};
} // namespace cutum
