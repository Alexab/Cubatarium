#include "Render/Pipeline/GreedyTransparentSort.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <unordered_map>

namespace
{

int gFails = 0;

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL: " << msg << "\n";
    ++gFails;
  }
}

} // namespace

int main()
{
  using namespace cutum;
  GreedyMeshBatch near_batch;
  near_batch.blockId = 1;
  near_batch.vertices.push_back({});
  near_batch.vertices.front().px = 0.0f;
  near_batch.vertices.front().py = 0.0f;
  near_batch.vertices.front().pz = 0.0f;
  near_batch.vertices.push_back({});
  near_batch.vertices.back().px = 1.0f;
  near_batch.vertices.back().py = 1.0f;
  near_batch.vertices.back().pz = 1.0f;

  GreedyMeshBatch far_batch = near_batch;
  far_batch.blockId = 2;
  far_batch.vertices.front().px = 100.0f;
  far_batch.vertices.front().py = 100.0f;
  far_batch.vertices.front().pz = 100.0f;
  far_batch.vertices.back().px = 101.0f;
  far_batch.vertices.back().py = 101.0f;
  far_batch.vertices.back().pz = 101.0f;

  const glm::vec3 cam(0.0f, 0.0f, 0.0f);
  const float near_d = GreedyBatchViewDistance(near_batch, cam);
  const float far_d = GreedyBatchViewDistance(far_batch, cam);
  Expect(far_d > near_d, "far batch has larger view distance");

  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  std::vector<GreedyMeshBatch> batches{near_batch, far_batch};
  SortTransparentGreedyBatches(batches, cam, registry);
  Expect(batches[0].blockId == 2, "CPU sort draws far batch first");

  // Pairwise distance tolerances can form a cycle across three materials.
  const auto point = [](BlockId id, float x)
  {
    GreedyMeshBatch batch;
    batch.blockId = id;
    batch.vertices.push_back({});
    batch.vertices.front().px = x;
    batch.vertices.front().py = batch.vertices.front().pz = 0.0f;
    return batch;
  };
  const std::array<GreedyMeshBatch, 3> samples{
      point(1, 1.0f), point(2, 1.2f), point(3, 1.4f)};
  std::array<int, 3> order{0, 1, 2};
  do
  {
    batches = {samples[order[0]], samples[order[1]], samples[order[2]]};
    SortTransparentGreedyBatches(batches, cam, registry);
    Expect(batches[0].blockId == 3 && batches[1].blockId == 1 &&
               batches[2].blockId == 2,
           "quarter-block bands give one order across all permutations");
  } while (std::next_permutation(order.begin(), order.end()));
  batches = {point(1, 1.0f), point(1, 1.2f)};
  SortTransparentGreedyBatches(batches, cam, registry);
  Expect(batches.front().vertices.front().px == 1.2f,
         "same material in one band draws farther geometry first");

  if (gFails != 0)
  {
    std::cerr << "greedy_transparent_sort_test: " << gFails << " failures\n";
    return 1;
  }
  std::cout << "greedy_transparent_sort_test: ok\n";
  return 0;
}
