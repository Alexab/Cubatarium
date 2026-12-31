#include "Render/Engine/GreedyVertexPool.h"
#include "Render/Mesh/GeometryWorkObservation.h"
#include "Gpu/GlIncludes.h"
#include "glog/logging.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
namespace cutum
{
bool UGreedyVertexPool::SyncRequested()
{
  // Opt-in only: per-batch fence waits made wall≈2s (<1 FPS) on full pool
  // rewrite. CUBATARIUM_POOL_SYNC=1 → wait once in Reserve before bump reset.
  static const bool sync = [] {
    const char *env = std::getenv("CUBATARIUM_POOL_SYNC");
    return env && env[0] == '1';
  }();
  return sync;
}
namespace
{
constexpr unsigned int kArrayBuffer = GL_ARRAY_BUFFER;
constexpr unsigned int kElementArrayBuffer = GL_ELEMENT_ARRAY_BUFFER;
enum class PoolFencePoll : uint8_t
{
  Signaled = 0,
  Pending = 1,
  Failed = 2,
};
PoolFencePoll PollPoolFence(void *fence_void, bool blocking,
                            uint64_t timeout_ns, double &wait_ms_acc)
{
  if (!fence_void)
  {
    return PoolFencePoll::Signaled;
  }
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)blocking;
  (void)timeout_ns;
  (void)wait_ms_acc;
  return PoolFencePoll::Signaled;
#else
  auto *fence = static_cast<GLsync>(fence_void);
  const auto t0 = std::chrono::steady_clock::now();
  const GLbitfield flags =
      blocking ? GL_SYNC_FLUSH_COMMANDS_BIT : static_cast<GLbitfield>(0);
  const GLuint64 timeout = blocking ? timeout_ns : 0;
  const GLenum r = glClientWaitSync(fence, flags, timeout);
  if (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED)
  {
    if (blocking)
    {
      wait_ms_acc += std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - t0)
                         .count();
    }
    return PoolFencePoll::Signaled;
  }
  if (r == GL_TIMEOUT_EXPIRED)
  {
    return PoolFencePoll::Pending;
  }
  return PoolFencePoll::Failed;
#endif
}
void DeletePoolFence(void *&fence_void)
{
  if (!fence_void)
  {
    return;
  }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  glDeleteSync(static_cast<GLsync>(fence_void));
#endif
  fence_void = nullptr;
}
void *InsertDrawFence()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  return nullptr;
#else
  return glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
#endif
}
} // namespace
void UGreedyVertexPool::FlushPendingRetireWithDrawFence()
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  for (const GreedyGpuPoolFreeSlot &slot : PendingRetireList)
  {
    FreeList.push_back(slot);
  }
  PendingRetireList.clear();
  return;
#else
  if (PendingRetireList.empty())
  {
    return;
  }
  const uint64_t token =
      LastDrawFenceToken_ != 0 ? LastDrawFenceToken_ : ActiveDrawFenceToken_;
  if (token == 0)
  {
    return;
  }
  for (const GreedyGpuPoolFreeSlot &slot : PendingRetireList)
  {
    RetiredSlot retired;
    retired.slot = slot;
    retired.drawFenceToken = token;
    RetiredList.push_back(retired);
  }
  PendingRetireList.clear();
#endif
}
void UGreedyVertexPool::WaitUntilRetireQueuesDrained()
{
  // Nonblocking: no multi-frame driver wait on the render thread.
  FlushPendingRetireWithDrawFence();
  PollRetiredFences();
}
void UGreedyVertexPool::PollRetiredFences()
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  // A later signaled fence proves earlier commands complete in this GL stream.
  for (auto &entry : DrawFences)
  {
    const auto result = entry.second
                            ? PollPoolFence(entry.second, false, 0, FenceWaitMs)
                            : PoolFencePoll::Failed;
    if (result == PoolFencePoll::Signaled)
      CompletedDrawFenceToken_ =
          std::max(CompletedDrawFenceToken_, entry.first);
    else if (result == PoolFencePoll::Failed)
      ++FenceTimeoutN;
  }
  for (auto it = DrawFences.begin(); it != DrawFences.end();)
  {
    if (it->first <= CompletedDrawFenceToken_)
    {
      DeletePoolFence(it->second);
      it = DrawFences.erase(it);
    }
    else
      ++it;
  }
#endif
  size_t write = 0;
  for (size_t i = 0; i < RetiredList.size(); ++i)
  {
    const auto &entry = RetiredList[i];
    if (entry.drawFenceToken <= CompletedDrawFenceToken_)
    {
      AddFreeSlot(entry.slot);
      ++RetiredReclaimedN;
    }
    else
      RetiredList[write++] = entry;
  }
  RetiredList.resize(write);
}
void UGreedyVertexPool::BeginUploadFrame()
{
  FrameUnsyncUploads = 0;
  ActiveDrawFenceToken_ = 0;
  PollRetiredFences();
}
bool UGreedyVertexPool::EnsureCapacity(size_t vertex_bytes, size_t index_bytes)
{
  const size_t want_v = std::max(VertexCapacityBytes, vertex_bytes);
  const size_t want_i = std::max(IndexCapacityBytes, index_bytes);
  // Validate both signed GL sizes before replacing either store, even
  // when the combined capacity ceiling is disabled.
  constexpr auto max_store =
      static_cast<size_t>((std::numeric_limits<GLsizeiptr>::max)());
  if (want_v > max_store || want_i > max_store)
    return false;
  if (MaxCapacityBytes > 0 &&
      (want_v > MaxCapacityBytes || want_i > MaxCapacityBytes - want_v))
    return false; // Cap rejection must not alter either live buffer.
  auto grow = [](GLuint &buffer, size_t &capacity, size_t wanted)
  {
    if (wanted <= capacity)
      return true;
    GLuint replacement = 0;
    glGenBuffers(1, &replacement);
    glBindBuffer(GL_COPY_WRITE_BUFFER, replacement);
    glBufferData(GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>(wanted), nullptr,
                 GL_DYNAMIC_DRAW);
    GLint64 actual_size = 0;
    glGetBufferParameteri64v(GL_COPY_WRITE_BUFFER, GL_BUFFER_SIZE,
                             &actual_size);
    if (actual_size < 0 || static_cast<size_t>(actual_size) < wanted)
    {
      glDeleteBuffers(1, &replacement);
      glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
      return false;
    }
    if (buffer && capacity)
    {
      glBindBuffer(GL_COPY_READ_BUFFER, buffer);
      GeometryWorkObservation::NoteGeometryCopy(capacity);
      glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0,
                          static_cast<GLsizeiptr>(capacity));
      glDeleteBuffers(1, &buffer);
    }
    buffer = replacement;
    capacity = wanted;
    glBindBuffer(GL_COPY_READ_BUFFER, 0);
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    return true;
  };
  if (want_v > VertexCapacityBytes || want_i > IndexCapacityBytes)
    StorageReadyAfterToken_ = NextFenceToken_;
  return grow(VertexVbo, VertexCapacityBytes, want_v) &&
         grow(IndexEbo, IndexCapacityBytes, want_i);
}
bool UGreedyVertexPool::Reserve(size_t vertex_bytes, size_t index_bytes)
{
  WaitUntilRetireQueuesDrained();
  if (LiveAllocationCount != 0 || !RetiredList.empty() ||
      !PendingRetireList.empty())
    return false;
  if (!EnsureCapacity(vertex_bytes, index_bytes))
    return false;
  ++ReserveBumpN;
  VertexUsedBytes = 0;
  IndexUsedBytes = 0;
  FreeList.clear();
  LiveHandles_.clear();
  OffsetGeneration_.clear();
  NextAllocationId_ = 1;
  return true;
}
bool UGreedyVertexPool::EnsureMinCapacity(size_t vertex_bytes,
                                          size_t index_bytes)
{
  return EnsureCapacity((std::max)(vertex_bytes, VertexCapacityBytes),
                        (std::max)(index_bytes, IndexCapacityBytes));
}
bool UGreedyVertexPool::TryAllocateFromFreeList(size_t vertex_bytes,
                                                size_t index_bytes,
                                                GreedyGpuPoolAllocation &out)
{
  size_t best = FreeList.size();
  size_t best_waste = (std::numeric_limits<size_t>::max)();
  for (size_t i = 0; i < FreeList.size(); ++i)
  {
    const GreedyGpuPoolFreeSlot &slot = FreeList[i];
    if (slot.vertexBytes >= vertex_bytes && slot.indexBytes >= index_bytes)
    {
      const size_t waste = (slot.vertexBytes - vertex_bytes) +
                           (slot.indexBytes - index_bytes);
      if (waste < best_waste)
      {
        best = i;
        best_waste = waste;
      }
    }
  }
  if (best == FreeList.size())
  {
    return false;
  }

  GreedyGpuPoolFreeSlot slot = FreeList[best];
  out.vertexByteOffset = slot.vertexByteOffset;
  out.indexByteOffset = slot.indexByteOffset;
  FreeList.erase(FreeList.begin() + static_cast<std::ptrdiff_t>(best));

  // Keep the unused tail when a larger freed batch is reused for a smaller
  // mesh. Dropping this remainder made the bump allocator leak capacity over
  // long flights even though many retired ranges had been reclaimed.
  slot.vertexByteOffset += vertex_bytes;
  slot.indexByteOffset += index_bytes;
  slot.vertexBytes -= vertex_bytes;
  slot.indexBytes -= index_bytes;
  if (slot.vertexBytes > 0 && slot.indexBytes > 0)
  {
    AddFreeSlot(slot);
  }
  return true;
}

void UGreedyVertexPool::AddFreeSlot(GreedyGpuPoolFreeSlot slot)
{
  if (slot.vertexBytes == 0 || slot.indexBytes == 0)
  {
    return;
  }
  const auto it = std::lower_bound(
      FreeList.begin(), FreeList.end(), slot.vertexByteOffset,
      [](const GreedyGpuPoolFreeSlot &entry, size_t offset)
      { return entry.vertexByteOffset < offset; });
  size_t index = static_cast<size_t>(std::distance(FreeList.begin(), it));
  FreeList.insert(it, slot);

  const auto merges_before = [](const GreedyGpuPoolFreeSlot &left,
                                const GreedyGpuPoolFreeSlot &right)
  {
    return left.vertexByteOffset + left.vertexBytes ==
               right.vertexByteOffset &&
           left.indexByteOffset + left.indexBytes == right.indexByteOffset;
  };

  // Ranges are paired in allocation order. Coalesce only when both backing
  // buffers are contiguous in that same order; otherwise keep the ranges
  // separate so neither live allocation can be overlapped.
  if (index > 0 && merges_before(FreeList[index - 1], FreeList[index]))
  {
    FreeList[index - 1].vertexBytes += FreeList[index].vertexBytes;
    FreeList[index - 1].indexBytes += FreeList[index].indexBytes;
    FreeList.erase(FreeList.begin() + static_cast<std::ptrdiff_t>(index));
    --index;
  }
  while (index + 1 < FreeList.size() &&
         merges_before(FreeList[index], FreeList[index + 1]))
  {
    FreeList[index].vertexBytes += FreeList[index + 1].vertexBytes;
    FreeList[index].indexBytes += FreeList[index + 1].indexBytes;
    FreeList.erase(FreeList.begin() +
                   static_cast<std::ptrdiff_t>(index + 1));
  }
}
void UGreedyVertexPool::Free(const GreedyGpuPoolAllocation &alloc)
{
  if (alloc.vertexCount == 0 || alloc.indexCount == 0)
    return;
  PollRetiredFences();
  bool found_live = false;
  for (size_t i = 0; i < LiveHandles_.size(); ++i)
  {
    const LiveHandle &h = LiveHandles_[i];
    if (h.vertexByteOffset == alloc.vertexByteOffset &&
        h.indexByteOffset == alloc.indexByteOffset &&
        h.allocationId == alloc.allocationId &&
        h.generation == alloc.generation)
    {
      LiveHandles_[i] = LiveHandles_.back();
      LiveHandles_.pop_back();
      found_live = true;
      break;
    }
  }
  if (!found_live)
  {
    ++DoubleFreeN_;
    return;
  }
  GreedyGpuPoolFreeSlot slot;
  slot.vertexByteOffset = alloc.vertexByteOffset;
  slot.indexByteOffset = alloc.indexByteOffset;
  slot.vertexBytes = alloc.vertexCount * sizeof(GreedyMeshVertex);
  slot.indexBytes = alloc.indexCount * sizeof(uint32_t);
  if (LiveAllocationCount > 0)
    --LiveAllocationCount;
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  AddFreeSlot(slot); // GLES uses synchronized SubData.
#else
  if (LastDrawFenceToken_ <= CompletedDrawFenceToken_)
    AddFreeSlot(slot);
  else
    RetiredList.push_back({slot, LastDrawFenceToken_});
#endif
}

bool UGreedyVertexPool::DebugLiveFreeRetiredDisjoint() const
{
  auto overlaps = [](size_t v, size_t i, size_t ov, size_t oi) {
    return v == ov && i == oi;
  };
  for (const LiveHandle &h : LiveHandles_)
  {
    for (const GreedyGpuPoolFreeSlot &slot : FreeList)
    {
      if (overlaps(h.vertexByteOffset, h.indexByteOffset, slot.vertexByteOffset,
                   slot.indexByteOffset))
        return false;
    }
    for (const RetiredSlot &r : RetiredList)
    {
      if (overlaps(h.vertexByteOffset, h.indexByteOffset, r.slot.vertexByteOffset,
                   r.slot.indexByteOffset))
        return false;
    }
    for (const GreedyGpuPoolFreeSlot &slot : PendingRetireList)
    {
      if (overlaps(h.vertexByteOffset, h.indexByteOffset, slot.vertexByteOffset,
                   slot.indexByteOffset))
        return false;
    }
  }
  return true;
}
GreedyGpuPoolAllocation
UGreedyVertexPool::Allocate(const GreedyMeshBatch &batch)
{
  GeometryWorkObservation::NotePoolAllocation();
  PollRetiredFences();
  GreedyGpuPoolAllocation alloc;
  alloc.vertexCount = batch.vertices.size();
  alloc.indexCount = batch.indices.size();
  alloc.indexCountGl = static_cast<GLsizei>(batch.indices.size());
  if (alloc.vertexCount == 0 || alloc.indexCount == 0)
  {
    return alloc;
  }
  const size_t vertex_bytes = alloc.vertexCount * sizeof(GreedyMeshVertex);
  const size_t index_bytes = alloc.indexCount * sizeof(uint32_t);
  if (!TryAllocateFromFreeList(vertex_bytes, index_bytes, alloc))
  {
    if (vertex_bytes > (std::numeric_limits<size_t>::max)() - VertexUsedBytes ||
        index_bytes > (std::numeric_limits<size_t>::max)() - IndexUsedBytes)
      return {};
    const size_t needed_vertex = VertexUsedBytes + vertex_bytes;
    const size_t needed_index = IndexUsedBytes + index_bytes;
    if (needed_vertex > VertexCapacityBytes ||
        needed_index > IndexCapacityBytes)
    {
      // Amortized 1.5x growth for appends (both opaque and transparent) to avoid
      // O(N^2) buffer reallocations/copies when exceeding the initial reserve.
      // Explicit reserves retain their exact size contract. Near a limit,
      // request just the required space instead of refusing an otherwise
      // admissible draw.
      const auto target = [&](size_t used, size_t capacity) {
        if (used <= capacity ||
            capacity > (std::numeric_limits<size_t>::max)() - capacity / 2)
          return used;
        return (std::max)(used, capacity + capacity / 2);
      };
      const size_t v = target(needed_vertex, VertexCapacityBytes);
      const size_t i = target(needed_index, IndexCapacityBytes);
      const bool extra = v != needed_vertex || i != needed_index;
      if (!(extra && EnsureCapacity(v, i)) && !EnsureCapacity(needed_vertex, needed_index))
        return {};
    }
    alloc.vertexByteOffset = VertexUsedBytes;
    alloc.indexByteOffset = IndexUsedBytes;
    VertexUsedBytes += vertex_bytes;
    IndexUsedBytes += index_bytes;
  }
  glBindBuffer(kArrayBuffer, VertexVbo);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  {
    const bool allow_unsync =
        CompletedDrawFenceToken_ >= StorageReadyAfterToken_ &&
        MaxUnsyncUploadsPerFrame > 0 &&
        FrameUnsyncUploads < MaxUnsyncUploadsPerFrame;
    if (allow_unsync)
    {
      ++UnsyncUploads;
      ++FrameUnsyncUploads;
    }
    void *mapped =
        allow_unsync
            ? glMapBufferRange(kArrayBuffer,
                               static_cast<GLintptr>(alloc.vertexByteOffset),
                               static_cast<GLsizeiptr>(vertex_bytes),
                               GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
                                   GL_MAP_UNSYNCHRONIZED_BIT)
            : nullptr;
    if (mapped)
    {
      GeometryWorkObservation::NoteVertexWrite(vertex_bytes);
      std::memcpy(mapped, batch.vertices.data(), vertex_bytes);
      glUnmapBuffer(kArrayBuffer);
    }
    else
    {
      GeometryWorkObservation::NoteVertexWrite(vertex_bytes);
      glBufferSubData(
          kArrayBuffer, static_cast<GLintptr>(alloc.vertexByteOffset),
          static_cast<GLsizeiptr>(vertex_bytes), batch.vertices.data());
    }
  }
#else
  GeometryWorkObservation::NoteVertexWrite(vertex_bytes);
  glBufferSubData(kArrayBuffer, static_cast<GLintptr>(alloc.vertexByteOffset),
                  static_cast<GLsizeiptr>(vertex_bytes), batch.vertices.data());
#endif
  glBindBuffer(kElementArrayBuffer, IndexEbo);
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  {
    const bool allow_unsync =
        CompletedDrawFenceToken_ >= StorageReadyAfterToken_ &&
        MaxUnsyncUploadsPerFrame > 0 &&
        FrameUnsyncUploads < MaxUnsyncUploadsPerFrame;
    if (allow_unsync)
    {
      ++UnsyncUploads;
      ++FrameUnsyncUploads;
    }
    void *mapped =
        allow_unsync
            ? glMapBufferRange(kElementArrayBuffer,
                               static_cast<GLintptr>(alloc.indexByteOffset),
                               static_cast<GLsizeiptr>(index_bytes),
                               GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
                                   GL_MAP_UNSYNCHRONIZED_BIT)
            : nullptr;
    if (mapped)
    {
      GeometryWorkObservation::NoteIndexWrite(index_bytes);
      std::memcpy(mapped, batch.indices.data(), index_bytes);
      glUnmapBuffer(kElementArrayBuffer);
    }
    else
    {
      GeometryWorkObservation::NoteIndexWrite(index_bytes);
      glBufferSubData(
          kElementArrayBuffer, static_cast<GLintptr>(alloc.indexByteOffset),
          static_cast<GLsizeiptr>(index_bytes), batch.indices.data());
    }
  }
#else
  GeometryWorkObservation::NoteIndexWrite(index_bytes);
  glBufferSubData(kElementArrayBuffer,
                  static_cast<GLintptr>(alloc.indexByteOffset),
                  static_cast<GLsizeiptr>(index_bytes), batch.indices.data());
#endif
  glBindBuffer(kArrayBuffer, 0);
  glBindBuffer(kElementArrayBuffer, 0);
  alloc.allocationId = NextAllocationId_++;
  {
    const auto key =
        std::make_pair(alloc.vertexByteOffset, alloc.indexByteOffset);
    uint32_t &gen = OffsetGeneration_[key];
    ++gen;
    alloc.generation = gen;
  }
  ++LiveAllocationCount;
  LiveHandles_.push_back(LiveHandle{alloc.vertexByteOffset,
                                    alloc.indexByteOffset, alloc.allocationId,
                                    alloc.generation});
  return alloc;
}
void UGreedyVertexPool::SignalDrawComplete()
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  PollRetiredFences();
  LastDrawFenceToken_ = NextFenceToken_++;
  DrawFences.emplace(LastDrawFenceToken_, InsertDrawFence());
#endif
}
void UGreedyVertexPool::SignalUploadComplete()
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (!SyncRequested())
  {
    return;
  }
  DeletePoolFence(UploadFence);
  UploadFence = InsertDrawFence();
#endif
}
void UGreedyVertexPool::Reset()
{
  (void)Reserve(VertexCapacityBytes, IndexCapacityBytes);
}
void UGreedyVertexPool::Destroy()
{
  DeletePoolFence(UploadFence);
  for (auto &entry : DrawFences)
    DeletePoolFence(entry.second);
  DrawFences.clear();
  CompletedDrawFenceToken_ = 0;
  LiveAllocationCount = 0;
  LiveHandles_.clear();
  OffsetGeneration_.clear();
  NextAllocationId_ = 1;
  DoubleFreeN_ = 0;
  RetiredList.clear();
  PendingRetireList.clear();
  LastDrawFenceToken_ = 0;
  ActiveDrawFenceToken_ = 0;
  if (IndexEbo != 0)
  {
    glDeleteBuffers(1, &IndexEbo);
    IndexEbo = 0;
  }
  if (VertexVbo != 0)
  {
    glDeleteBuffers(1, &VertexVbo);
    VertexVbo = 0;
  }
  VertexCapacityBytes = 0;
  IndexCapacityBytes = 0;
  VertexUsedBytes = 0;
  IndexUsedBytes = 0;
  FreeList.clear();
}
} // namespace cutum
