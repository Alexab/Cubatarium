#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "Creatures/Visual/CreatureDrawQueue.h"

namespace cutum
{
// One append followed by a flush, excluding the separately owned models,
// palette, sink and stack. Do not add these peaks to the retained census.
struct CreatureQueueStorage
{
  size_t retained{}, nextCapacity{}, replacement{}, pushPeak{}, flushPeak{};
  bool supported{};

  static CreatureQueueStorage Predict(size_t size, size_t capacity, size_t limit) noexcept
  {
    CreatureQueueStorage out;
#if defined(_MSVC_STL_VERSION) && _MSC_VER == 1952
    if (!StlSourceStorage::SupportedProfile() || size > capacity || capacity > limit || size == limit)
      return out;
    constexpr size_t width = sizeof(CreatureDrawRequest);
    static_assert(alignof(CreatureDrawRequest) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);
    StlSourceStorage storage;
    storage.Buffer(capacity, width);
    out.retained = storage.bytes.requested;
    out.nextCapacity = capacity;
    if (size == capacity)
    {
      out.nextCapacity = capacity > limit - capacity / 2 ? limit :
          (std::max)(capacity + 1, capacity + capacity / 2);
      out.replacement = NameStorageBufferRequest(out.nextCapacity, width, storage.bytes);
      storage.Add(out.replacement);
    }
    out.pushPeak = storage.bytes.requested;
    if (!storage.bytes.supported)
      return out;
    const size_t count = size + 1;
    const size_t slots = count - count / 2;
    StlSourceStorage flush;
    flush.Buffer(out.nextCapacity, width);
    if (count > 32 && slots > 4096 / width)
      flush.Add(slots * width); // nothrow new, without vector alignment surcharge
    out.flushPeak = flush.bytes.requested;
    out.supported = storage.bytes.supported && flush.bytes.supported;
#endif
    return out;
  }

  static CreatureQueueStorage Inspect(const CreatureDrawQueue &queue) noexcept
  {
    const auto &v = queue.InspectRequests();
    return Predict(v.size(), v.capacity(), v.max_size());
  }

  // Treat every submitted range as visible. Capacity only grows, even if a
  // later clip test removes an entire actor. Skip non-growing appends.
  static CreatureQueueStorage FrameUpper(const CreatureDrawQueue &queue) noexcept
  {
    const auto &s = queue.InspectSources();
    const auto &v = queue.InspectRequests();
    if (!s.valid || s.covered != s.pushed || s.pushed > s.total || v.size() > s.pushed ||
        s.total > v.max_size() || s.initialCapacity > v.capacity())
      return {};
    size_t capacity = s.initialCapacity;
    size_t peak = 0;
    while (capacity < s.total)
    {
      const auto step = Predict(capacity, capacity, v.max_size());
      if (!step.supported || step.nextCapacity <= capacity)
        return {};
      peak = (std::max)(peak, step.pushPeak);
      capacity = step.nextCapacity;
    }
    if (capacity < v.capacity())
      return {};
    auto out = Predict(s.total ? s.total - 1 : 0, capacity, v.max_size());
    if (!out.supported)
      return {};
    out.nextCapacity = capacity;
    out.replacement = 0;
    out.pushPeak = (std::max)(peak, out.retained);
    if (!s.total)
      out.flushPeak = out.retained;
    return out;
  }
};
} // namespace cutum
