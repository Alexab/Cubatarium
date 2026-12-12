#pragma once
#include "Render/Mesh/ChunkDirtyStorageDomain.h"
#include <climits>
#include <type_traits>

namespace cutum
{
// Scope on the owner thread. A producer declares its coordinate region
// before invoking the cache. Nested callbacks must fit the same region.
// No queue walk, payload lease or retained per-coordinate metadata.
struct ChunkDirtyIngress
{
  enum Lane : size_t { Remesh, First, Priority, FirstRay, RemeshRay, Count };
  struct Region
  {
    glm::ivec3 center;
    int first, last;
    bool neighbors;
    std::optional<size_t> Size() const noexcept
    {
      if (first > last) return 0;
      const uint64_t height = uint64_t(int64_t(last) - first) + 1;
      const uint64_t columns = neighbors ? 9 : 1;
      if (height > INT_MAX / columns) return std::nullopt;
      return size_t(height * columns);
    }
    bool Contains(glm::ivec3 key) const noexcept
    {
      const int64_t radius = neighbors ? 1 : 0;
      const int64_t dx = int64_t(key.x) - center.x, dz = int64_t(key.z) - center.z;
      return key.y >= first && key.y <= last && dx >= -radius && dx <= radius &&
             dz >= -radius && dz <= radius;
    }
  };

  struct Witness
  {
    Region region;
    std::optional<ChunkDirtyStorageDomain> limit;
    std::array<size_t, Count> calls{};
    bool valid{};
    Witness(Region input, std::optional<ChunkDirtyStorageDomain> projection)
      : region(input), limit(projection), valid(limit.has_value() && input.Size().has_value()) {}

    // Borrow a pass-local predicate only for the lifetime of the observer.
    const void *context{};
    bool (*contains)(const void *, glm::ivec3) noexcept{};
    template<class Predicate, std::enable_if_t<
        std::is_nothrow_invocable_r_v<bool, const Predicate &, glm::ivec3>, int> = 0>
    Witness(Predicate &predicate, std::optional<ChunkDirtyStorageDomain> projection)
      : region{}, limit(projection), valid(limit.has_value()), context(&predicate),
        contains([](const void *p, glm::ivec3 key) noexcept {
          return (*static_cast<const Predicate *>(p))(key);
        }) {}
    bool Accepts(glm::ivec3 key) const
    {
      return contains ? contains(context,key) : region.Contains(key);
    }

    void Check(const UChunkDirtySet &dirty) noexcept
    {
      if (!valid) return;
      const auto now = dirty.GetStorageSourceSnapshot();
      valid = now.Complete() && now.owner == limit->owner && now.heap.requested <= limit->retained;
      for (size_t i = 0; valid && i < now.Count; ++i)
      {
        const auto &a = now.cells[i], &b = limit->cells[i];
        valid = a.elements <= b.elements && a.capacity <= b.capacity &&
                a.buffer_requested <= b.buffer_requested && a.requested <= b.requested;
      }
    }
  };

  inline static thread_local Witness *observer{};
  struct Scope
  {
    Witness *previous = observer;
    explicit Scope(Witness &current) noexcept
    {
      if (previous) previous->valid = current.valid = false;
      observer = &current;
    }
    ~Scope() { observer = previous; }
    Scope(const Scope &) = delete;
  };

  // Each entry can introduce at most its argument, even on partial
  // allocation failure. Promotions can also keep a pin on that same key.
  struct Entry
  {
    Witness *watch = observer;
    const UChunkDirtySet &owner;
    Entry(const UChunkDirtySet &dirty, Lane lane, glm::ivec3 key) noexcept : owner(dirty)
    {
      if (!watch) return;
      auto &calls = watch->calls[lane];
      if (!watch->Accepts(key) || calls == SIZE_MAX)
        watch->valid = false;
      else
        ++calls;
      watch->Check(owner);
    }
    ~Entry() { if (watch) watch->Check(owner); }
  };
};
}
