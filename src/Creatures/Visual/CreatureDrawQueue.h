#ifndef CREATUREDRAWQUEUE_H
#define CREATUREDRAWQUEUE_H

#include "Creatures/Visual/CreatureDrawClipBounds.h"
#include "Creatures/Visual/CreatureDrawRequest.h"
#include "Creatures/Visual/CreatureDrawSink.h"
#include "Render/Items/ItemDrawVisibility.h"
#include <algorithm>
#include <array>
#include <vector>

namespace cutum
{

class UGeometryEngine;

/// Queue ordering: stable by draw kind, then texture id, so same-texture
/// requests stay adjacent for batching.
inline bool CreatureDrawRequestLess(const CreatureDrawRequest &a,
                                    const CreatureDrawRequest &b)
{
  if (a.Kind != b.Kind)
  {
    return static_cast<int>(a.Kind) < static_cast<int>(b.Kind);
  }
  return a.Texture < b.Texture;
}

/// Sorts requests into flush order (stable: kind, then texture).
inline void SortCreatureDrawRequests(std::vector<CreatureDrawRequest> &requests)
{
  std::stable_sort(requests.begin(), requests.end(), CreatureDrawRequestLess);
}

enum class DrawSource { Rigid, Sprite, Gltf, Bone, Worn, Held, WorldItem, Count };

struct CreatureDrawSources
{
  std::array<size_t, static_cast<size_t>(DrawSource::Count)> upper{};
  size_t initialCapacity{}, total{}, pushed{}, covered{};
  bool valid{true};
};

class CreatureDrawQueue
{
public:
  void Clear()
  {
    Requests.clear();
    Sources = {};
    Sources.initialCapacity = Requests.capacity();
  }
  const CreatureDrawSources &InspectSources() const noexcept { return Sources; }

  // Declare a non-nested producer loop before it emits requests. Discarding
  // clipped draws later cannot undo the storage needed to submit them.
  class SourceRange
  {
  public:
    SourceRange(CreatureDrawQueue *queue, DrawSource source, size_t count, size_t copies = 1) noexcept
        : state(queue ? &queue->Sources : nullptr)
    {
      if (!state) return;
      first = state->pushed;
      const auto index = static_cast<size_t>(source);
      if (index >= state->upper.size() || (count && copies > (SIZE_MAX - state->total) / count))
      {
        state->valid = false;
        return;
      }
      bound = count * copies;
      state->upper[index] += bound;
      state->total += bound;
    }
    SourceRange(const SourceRange &) = delete;
    SourceRange &operator=(const SourceRange &) = delete;
    ~SourceRange()
    {
      if (!state) return;
      if (state->covered != first || state->pushed < first || state->pushed - first > bound)
        state->valid = false;
      state->covered = state->pushed;
    }
  private:
    CreatureDrawSources *state;
    size_t first{}, bound{};
  };
  void Push(CreatureDrawRequest request)
  {
    Requests.push_back(std::move(request));
    if (Sources.pushed == SIZE_MAX)
      Sources.valid = false;
    else
      ++Sources.pushed;
  }
  /// Gives every request pushed since `first` the creature's local light.
  void StampLight(size_t first, const glm::vec2 &light)
  {
    for (size_t i = first; i < Requests.size(); ++i)
    {
      Requests[i].Light = light;
    }
  }
  /// Gives every request pushed since `first` the creature's fog factor.
  void StampFog(size_t first, float fog)
  {
    for (size_t i = first; i < Requests.size(); ++i)
    {
      Requests[i].Fog = fog;
    }
  }
  void Flush(ICreatureDrawSink &sink);

  size_t Size() const { return Requests.size(); }
#if defined(_MSVC_STL_VERSION) && _MSC_VER == 1952
  // MSVC 14.52 stable_sort uses insertion sort or one temporary buffer.
  // This is additional heap payload only. The queue retains its capacity.
  size_t SortScratchUpperBytes() const noexcept
  {
    const size_t slots = Size() - Size() / 2;
    constexpr size_t width = sizeof(CreatureDrawRequest);
    // slots <= Requests.size() so the product fits for this live vector.
    return Size() <= 32 || slots <= 4096 / width ? 0 : slots * width;
  }
#endif
  const std::vector<CreatureDrawRequest> &InspectRequests() const { return Requests; }
  /// Query before Flush sorts the queue; `first` begins one actor's requests.
  bool RangeIntersectsClip(size_t first)const
  {
    if(first>=Requests.size())return true;
    for(size_t i=first;i<Requests.size();++i)
    {
      CreatureDrawClipBounds part;
      part.Add(Requests[i]);
      if(part.Intersects())return true;
    }
    return false;
  }
  void DiscardSince(size_t first)
  {
    if(first<Requests.size())Requests.resize(first);
  }

  /// Known item surfaces use actual world bounds. Unknown request kinds stay
  /// admitted until they supply a world envelope; never substitute a unit box.
  bool ItemRangeIntersectsDistance(size_t first, glm::vec3 camera,
                                   float distance) const
  {
    if (first >= Requests.size())
      return true;
    for (size_t i = first; i < Requests.size(); ++i)
    {
      const auto &request = Requests[i];
      if (request.Kind == CreatureDrawKind::ItemSurface && request.ItemSurface)
      {
        if (ItemIntersectsDrawDistance(*request.ItemSurface, camera, distance))
          return true;
      }
      else if (!request.WorldBounds ||
               BoundsIntersectDrawDistance(*request.WorldBounds, camera,
                                           distance))
        return true;
    }
    return false;
  }

private:
  CreatureDrawSources Sources;
  std::vector<CreatureDrawRequest> Requests;
};

} // namespace cutum

#endif
