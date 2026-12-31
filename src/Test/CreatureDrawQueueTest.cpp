#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Items/ItemDrawRequest.h"
#if defined(_MSVC_STL_VERSION) && _MSC_VER == 1952
#include "Test/OrdinaryNewObservation.h"
#include "Diagnostics/MemoryAccounting/CreatureQueueStorage.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#endif

#include <iostream>
#include <vector>

namespace
{

void Expect(bool condition, const char *message, int &failures)
{
  if (!condition)
  {
    std::cerr << "creature_draw_queue_test: " << message << '\n';
    ++failures;
  }
}

cutum::CreatureDrawRequest MakeRequest(cutum::CreatureDrawKind kind,
                                       unsigned texture, float marker)
{
  cutum::CreatureDrawRequest request;
  request.Kind = kind;
  request.Texture = texture;
  request.Mvp[0][0] = marker;
  return request;
}

#if defined(_MSVC_STL_VERSION) && _MSC_VER == 1952
struct CountingSink final : cutum::ICreatureDrawSink
{
  size_t calls{};
  void SetCreatureFog(float) override { ++calls; }
  void DrawTexturedPart(const glm::mat4 &, GLuint, cutum::CreaturePartMesh) override {}
  void DrawBoneSkeletonMesh(const glm::mat4 &, GLuint, const cutum::BoneSkeletonCubeMeshCpu &) override {}
  void DrawSkinnedMesh(const glm::mat4 &, GLuint, const cutum::GltfPrimitiveCpu &,
                       const std::shared_ptr<const std::vector<glm::mat4>> &) override {}
  void DrawBoxWireframe(const glm::mat4 &, const glm::vec4 &) override {}
  void DrawBillboard(const glm::mat4 &, GLuint, const glm::vec4 &) override {}
};

void CheckItemStorage(size_t count, int &failures)
{
  using namespace cutum;
  const std::filesystem::path path(std::wstring(96, L'p'));
  size_t control{}, payload{}, retained{};
  {
    observation::Scope scope;
    {
      CreatureDrawQueue queue;
      auto item = std::make_shared<ItemDrawRequest>();
      StlSourceStorage owner;
      AddVisualAssetControl<ItemDrawRequest>(owner);
      control = owner.bytes.requested;
      const auto check = [&] {
        StlSourceStorage measured;
        MeasureVisualPayload(*item, measured);
        Expect(measured.bytes.supported && measured.bytes.requested > payload &&
               observation::State.live == control + measured.bytes.requested,
               "item path and visual state storage", failures);
        payload = measured.bytes.requested;
      };
      check();
      item->Path = path;
      check();
      for (size_t i = 0; i < count; ++i)
      {
        const auto key = std::string(48, 'k') + std::to_string(i);
        item->State.NodeTransforms.emplace(key, glm::mat4(1.f));
        item->State.HiddenNodes.insert(key);
        item->State.VisibleRoots.insert(key);
      }
      if (count) check();
      for (int i = 0; i < 2; ++i)
      {
        CreatureDrawRequest draw;
        draw.Kind = CreatureDrawKind::ItemSurface;
        draw.ItemSurface = item;
        queue.Push(std::move(draw));
      }
      item.reset();
      retained = CreatureQueueStorage::Inspect(queue).retained;
      Expect(observation::State.live == retained + control + payload,
             "two surface references share one payload", failures);
      queue.DiscardSince(1);
      Expect(queue.Size() == 1 && observation::State.live == retained + control + payload,
             "discard keeps shared item alive", failures);
      queue.Clear();
      Expect(observation::State.live == retained && observation::State.blocks == 1,
             "clear retires final item and keeps vector", failures);
    }
    Expect(!observation::State.live && !observation::State.blocks, "item queue retired", failures);
  }
  std::cout << "item storage nodes=" << count << " control=" << control
            << " payload=" << payload << " retained=" << retained << '\n';
}

void CheckSources(int &failures)
{
  using namespace cutum;
  using Range = CreatureDrawQueue::SourceRange;
  using Storage = CreatureQueueStorage;
  for (bool clip : {false,true})
  {
    observation::Scope scope;
    CreatureDrawQueue queue;
    for (size_t i = 0; i < 7; ++i)
    {
      const auto first = queue.Size();
      {
        Range parts(&queue, static_cast<DrawSource>(i), i+1, 3);
        for (size_t j = 0; j < (i+1)*3; ++j)
          queue.Push({});
      }
      if (clip && i % 2 == 0) queue.DiscardSince(first);
    }
    const auto plan = Storage::FrameUpper(queue);
    const auto &s = queue.InspectSources();
    Expect(plan.supported && s.total == 84 && s.pushed == 84 && s.covered == 84 &&
           s.upper == std::array<size_t,7>{3,6,9,12,15,18,21} &&
           queue.Size() == (clip ? 36 : 84), "source ranges before clip", failures);
    Expect(observation::State.peak <= plan.pushPeak && (clip || observation::State.peak == plan.pushPeak),
           "growth projection", failures);
    CountingSink sink;
    queue.Flush(sink);
    Expect(observation::State.peak <= (std::max)(plan.pushPeak, plan.flushPeak) &&
           observation::State.live + queue.SortScratchUpperBytes() <= plan.flushPeak,
           "sort projection", failures);
    const auto capacity = queue.InspectRequests().capacity();
    queue.Clear();
    const auto empty = Storage::FrameUpper(queue);
    Expect(empty.supported && empty.nextCapacity == capacity && empty.flushPeak == observation::State.live &&
           !s.pushed && !s.total, "retained empty queue", failures);
    { Range one(&queue, DrawSource::Sprite, 1); queue.Push({}); }
    Expect(Storage::FrameUpper(queue).pushPeak == observation::State.live, "reuse projection", failures);
  }
  CreatureDrawQueue queue;
  queue.Push({});
  Expect(!Storage::FrameUpper(queue).supported, "untracked push", failures);
  queue.Clear();
  { Range one(&queue, DrawSource::Sprite, 1); queue.Push({}); queue.Push({}); }
  Expect(!Storage::FrameUpper(queue).supported, "producer underestimate", failures);
  queue.Clear();
  { Range overflow(&queue, DrawSource::Worn, SIZE_MAX, 2); }
  Expect(!Storage::FrameUpper(queue).supported, "attachment product overflow", failures);
  queue.Clear();
  { Range huge(&queue, DrawSource::WorldItem, SIZE_MAX); }
  { Range extra(&queue, DrawSource::Held, 1); }
  Expect(!Storage::FrameUpper(queue).supported, "source sum overflow", failures);
  std::cout << "queue sources: 7 families, visible and clipped, retained reuse, 4 rejection controls\n";
}

void CheckGrowth(size_t count, bool refuse, int &failures)
{
  using namespace cutum;
  auto palette = std::make_shared<std::vector<glm::mat4>>(4);
  CreatureDrawRequest request;
  request.BoneMatrices = palette;
  size_t growths = 0, peak = 0, retained = 0, flush = 0;
  {
    observation::Scope scope;
    CreatureDrawQueue queue;
    const auto &v = queue.InspectRequests();
    for (size_t i = 0; i < count; ++i)
    {
      request.Mvp[0][0] = float(i);
      const auto plan = CreatureQueueStorage::Inspect(queue);
      Expect(plan.supported && plan.retained == observation::State.live, "current queue bytes", failures);
      if (plan.replacement)
      {
        ++growths;
        if (refuse)
        {
          const auto old = v.data();
          observation::State.fail_after = observation::State.attempts;
          bool failed = false;
          try { queue.Push(request); }
          catch (const std::bad_alloc &) { failed = true; }
          observation::State.fail_after = SIZE_MAX;
          Expect(failed && v.data() == old && v.size() == i && observation::State.live == retained &&
                 palette.use_count() == static_cast<long>(i + 2), "failed append rollback", failures);
        }
      }
      queue.Push(request);
      peak = (std::max)(peak, plan.pushPeak);
      retained = plan.replacement ? plan.replacement : plan.retained;
      flush = plan.flushPeak;
      Expect(v.capacity() == plan.nextCapacity && observation::State.live == retained &&
             observation::State.peak == peak && observation::State.blocks == 1,
             "one backing after overlapping growth", failures);
      if (plan.replacement && plan.retained)
        Expect(observation::State.peak > plan.replacement, "reject replacement alone", failures);
    }
    CountingSink sink;
    queue.Flush(sink);
    Expect(sink.calls == count && observation::State.live == retained &&
           observation::State.peak == (std::max)(peak, flush) &&
           observation::State.refusals == (refuse ? growths : 0), "flush phase peak", failures);
    for (size_t i = 0; i < v.size(); ++i)
      Expect(v[i].Mvp[0][0] == float(i) && v[i].BoneMatrices == palette, "retry preserves order", failures);
    queue.DiscardSince(count / 2);
    Expect(observation::State.live == retained && palette.use_count() == static_cast<long>(count/2 + 2),
           "discard retains backing only for discarded slots", failures);
    queue.Clear();
    const auto attempts = observation::State.attempts;
    Expect(observation::State.live == retained && palette.use_count() == 2, "clear retains backing", failures);
    for (size_t i = 0; i < count; ++i)
      queue.Push(request);
    Expect(observation::State.attempts == attempts && observation::State.live == retained,
           "reuse without allocation", failures);
  }
  Expect(!observation::State.live && !observation::State.blocks && palette.use_count() == 2,
         "queue destruction", failures);
  std::cout << "growth n=" << count << " refuse=" << refuse << " reallocations=" << growths
            << " peak=" << peak << " retained=" << retained << " flush=" << flush << '\n';
}

void CheckSortScratch(size_t count, unsigned mode, int &failures)
{
  using namespace cutum;
  CreatureDrawQueue queue;
  auto palette = std::make_shared<std::vector<glm::mat4>>(4);
  std::weak_ptr<const std::vector<glm::mat4>> owner = palette;
  std::vector<size_t> expected;
  for (size_t i = 0; i < count; ++i)
  {
    auto req = MakeRequest(static_cast<CreatureDrawKind>(i % 6), unsigned((count-i)%7), float(i));
    req.BoneMatrices = palette;
    queue.Push(std::move(req));
    expected.push_back(i);
  }
  palette.reset();
  const auto &requests = queue.InspectRequests();
  const auto capacity = requests.capacity();
  std::stable_sort(expected.begin(), expected.end(), [&](size_t a, size_t b) {
    return CreatureDrawRequestLess(requests[a], requests[b]);
  });
  const size_t upper = queue.SortScratchUpperBytes();
  CountingSink sink;
  {
    observation::Scope scope(mode == 2 ? 0 : SIZE_MAX, mode == 1 ? upper / 2 : SIZE_MAX);
    queue.Flush(sink);
  }
  const auto s = observation::Snapshot();
  constexpr auto width = sizeof(CreatureDrawRequest);
  const size_t peak = mode == 0 ? upper : mode == 1 ? upper / width / 2 * width : 0;
  Expect(!s.live && !s.blocks && s.max_request == upper && s.peak == peak,
         "sort scratch upper and release", failures);
  Expect(s.refusals == (!upper || !mode ? 0 : mode == 1 ? 1 : s.attempts) &&
         s.attempts == s.refusals + (peak != 0), "scratch fallback", failures);
  if (upper && !mode)
    Expect(s.peak > upper - 1, "reject undersized sort budget", failures);
  Expect(sink.calls == count && queue.Size() == count && requests.capacity() == capacity,
         "flush preserves queue storage", failures);
  for (size_t i = 0; i < requests.size() && i < expected.size(); ++i)
    Expect(requests[i].Mvp[0][0] == float(expected[i]) && requests[i].BoneMatrices == owner.lock(),
           "stable order and shared owner", failures);
  Expect(owner.use_count() == static_cast<long>(count), "palette aliases", failures);
  queue.Clear();
  Expect(owner.expired() && !queue.SortScratchUpperBytes(), "clear releases aliases", failures);
  std::cout << "sort n=" << count << " mode=" << mode << " width=" << width
            << " upper=" << upper << " peak=" << s.peak << " refused=" << s.refusals << '\n';
}
#endif
} // namespace

int main()
{
  using namespace cutum;
  int failures = 0;
#if defined(_MSVC_STL_VERSION) && _MSC_VER == 1952
  for (size_t n : {0, 1, 23, 32, 33, 36, 37, 64, 65, 257, 4096})
    for (unsigned mode = 0; mode < 3; ++mode)
      CheckSortScratch(n, mode, failures);
  for (size_t n : {0, 1, 18, 19, 36, 37, 4096})
    for (bool refuse : {false,true})
      CheckGrowth(n, refuse, failures);
  CheckSources(failures);
  for (size_t count : {0, 1, 16, 128})
    CheckItemStorage(count, failures);
  Expect(!CreatureQueueStorage::Predict(3,2,10).supported &&
         !CreatureQueueStorage::Predict(10,10,10).supported &&
         !CreatureQueueStorage::Predict(SIZE_MAX/2,SIZE_MAX/2,SIZE_MAX).supported &&
         CreatureQueueStorage::Predict(9,9,10).nextCapacity == 10, "growth limits", failures);
#endif

  {
    CreatureDrawQueue queue;
    Expect(queue.Size() == 0, "queue starts empty", failures);
    queue.Push(MakeRequest(CreatureDrawKind::TexturedPart, 3u, 1.f));
    queue.Push(MakeRequest(CreatureDrawKind::SkeletalMesh, 7u, 2.f));
    Expect(queue.Size() == 2, "push appends requests", failures);
    queue.Clear();
    Expect(queue.Size() == 0, "clear empties the queue", failures);
  }

  {
    // Flush ordering is exercised through the extracted sort because Flush
    // dispatches straight into the GL engine.
    std::vector<CreatureDrawRequest> requests;
    requests.push_back(MakeRequest(CreatureDrawKind::WireframeBox, 5u, 1.f));
    requests.push_back(MakeRequest(CreatureDrawKind::TexturedPart, 9u, 2.f));
    requests.push_back(MakeRequest(CreatureDrawKind::TexturedPart, 3u, 3.f));
    requests.push_back(MakeRequest(CreatureDrawKind::SkinnedMesh, 7u, 4.f));
    requests.push_back(MakeRequest(CreatureDrawKind::SkeletalMesh, 1u, 5.f));
    requests.push_back(MakeRequest(CreatureDrawKind::TexturedPart, 3u, 6.f));

    SortCreatureDrawRequests(requests);
    Expect(requests.size() == 6, "sort keeps every request", failures);
    const CreatureDrawKind expectedKinds[] = {
        CreatureDrawKind::TexturedPart, CreatureDrawKind::TexturedPart,
        CreatureDrawKind::TexturedPart, CreatureDrawKind::SkeletalMesh,
        CreatureDrawKind::SkinnedMesh,  CreatureDrawKind::WireframeBox};
    bool kindsInOrder = true;
    for (size_t i = 0; i < requests.size(); ++i)
    {
      kindsInOrder = kindsInOrder && requests[i].Kind == expectedKinds[i];
    }
    Expect(kindsInOrder, "requests sort by draw kind first", failures);

    const unsigned expectedTextures[] = {3u, 3u, 9u, 1u, 7u, 5u};
    bool texturesInOrder = true;
    for (size_t i = 0; i < requests.size(); ++i)
    {
      texturesInOrder =
          texturesInOrder && requests[i].Texture == expectedTextures[i];
    }
    Expect(texturesInOrder, "equal-kind requests sort by texture id", failures);

    Expect(requests[0].Mvp[0][0] == 3.f && requests[1].Mvp[0][0] == 6.f,
           "sort is stable for equal kind and texture", failures);
  }

  {
    Expect(!CreatureDrawRequestLess(
               MakeRequest(CreatureDrawKind::TexturedPart, 1u, 0.f),
               MakeRequest(CreatureDrawKind::TexturedPart, 1u, 0.f)),
           "comparator is irreflexive for equal requests", failures);
    Expect(CreatureDrawRequestLess(
               MakeRequest(CreatureDrawKind::TexturedPart, 1u, 0.f),
               MakeRequest(CreatureDrawKind::SkeletalMesh, 0u, 0.f)),
           "comparator orders kinds before textures", failures);
  }

  {
    struct Sink : ICreatureDrawSink
    {
      int Items{0};
      std::vector<unsigned> MeshIndices;
      glm::vec2 Light{0};
      float Fog{0};
      const ItemDrawRequest *Received{nullptr};
      void DrawTexturedPart(const glm::mat4 &, GLuint,
                            CreaturePartMesh) override
      {
      }
      void DrawBoneSkeletonMesh(const glm::mat4 &, GLuint,
                                const BoneSkeletonCubeMeshCpu &mesh) override
      {
        MeshIndices.push_back(mesh.indices.front());
      }
      void DrawSkinnedMesh(
          const glm::mat4 &, GLuint, const GltfPrimitiveCpu &primitive,
          const std::shared_ptr<const std::vector<glm::mat4>> &) override
      {
        MeshIndices.push_back(primitive.mesh.indices.front());
      }
      void DrawBoxWireframe(const glm::mat4 &, const glm::vec4 &) override {}
      void DrawBillboard(const glm::mat4 &, GLuint, const glm::vec4 &) override
      {
      }
      void SetCreatureLight(const glm::vec2 &value) override { Light = value; }
      void SetCreatureFog(float value) override { Fog = value; }
      void DrawItemSurface(const ItemDrawRequest &value) override
      {
        ++Items;
        Received = &value;
      }
    } sink;
    auto payload = std::make_shared<ItemDrawRequest>();
    CreatureDrawRequest request;
    request.Kind = CreatureDrawKind::ItemSurface;
    request.ItemSurface = payload;
    CreatureDrawQueue queue;
    queue.Push(std::move(request));
    queue.StampLight(0, {.2f, .7f});
    queue.StampFog(0, .35f);
    queue.Flush(sink);
    Expect(sink.Items == 1 && sink.Received == payload.get(),
           "queue preserves the item-only payload", failures);
    Expect(sink.Light == glm::vec2(.2f, .7f) && sink.Fog == .35f,
           "item requests inherit carrier light and fog", failures);
    queue.Clear();

    auto unskinned = std::make_shared<CreatureGltfMeshAsset>();
    auto skinned = std::make_shared<CreatureGltfMeshAsset>();
    unskinned->primitives.emplace_back().mesh.indices = {21};
    skinned->primitives.emplace_back().mesh.indices = {37};
    std::weak_ptr<CreatureGltfMeshAsset> oldUnskinned = unskinned;
    std::weak_ptr<CreatureGltfMeshAsset> oldSkinned = skinned;
    CreatureDrawRequest a, b;
    a.Kind = CreatureDrawKind::SkeletalMesh;
    a.SkeletalMesh = {unskinned, &unskinned->primitives.front().mesh};
    b.Kind = CreatureDrawKind::SkinnedMesh;
    b.SkinnedPrimitive = {skinned, &skinned->primitives.front()};
    b.BoneMatrices = std::make_shared<std::vector<glm::mat4>>(1);
    queue.Push(std::move(a));
    queue.Push(std::move(b));
    unskinned.reset();
    skinned.reset();
    Expect(!oldUnskinned.expired() && !oldSkinned.expired(),
           "queued aliases retain their parent buffers", failures);
    queue.Flush(sink);
    queue.Flush(sink);
    Expect(sink.MeshIndices == std::vector<unsigned>({21, 37, 21, 37}),
           "each pass draws the original buffers after the producer releases them", failures);
    queue.DiscardSince(1);
    Expect(!oldUnskinned.expired() && oldSkinned.expired(),
           "discard releases only the removed request's parent", failures);
    queue.Clear();
    Expect(oldUnskinned.expired(), "clear releases the last queued owner", failures);
  }

  if (failures != 0)
  {
    return 1;
  }
  std::cout << "creature_draw_queue_test: OK\n";
  return 0;
}
