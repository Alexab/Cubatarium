#include "Test/OrdinaryNewObservation.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Render/Mesh/GreedyFaceBatchStorage.h"
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace
{
using namespace cutum;
void Require(bool value, const char *message)
{
  if (!value) throw std::runtime_error(message);
}

// The previous two mesher implementations, kept as a separate parity and
// allocation-growth control. This does not call the new builder.
std::vector<GreedyMeshBatch> Previous(const std::vector<GreedyQuad> &quads,
                                      UBlockRegistry &registry, glm::ivec3 coord)
{
  std::unordered_map<BlockId, GreedyMeshBatch> by_id;
  for (const auto &q : quads)
  {
    auto &batch = by_id[q.Id];
    batch.blockId = q.Id;
    batch.Transparent = registry.IsTransparent(q.Id);
    batch.AlphaCutout = registry.GetRenderStyle(q.Id) == BlockRenderStyle::Cutout;
    const auto first = batch.vertices.size();
    AppendGreedyQuad(q, coord, batch.vertices, batch.indices);
    for (size_t i = first; i < batch.vertices.size(); ++i)
      ApplyVertexLight(batch.vertices[i], q.LightPacked);
  }
  std::vector<GreedyMeshBatch> output;
  output.reserve(by_id.size());
  for (auto &entry : by_id) output.push_back(std::move(entry.second));
  return output;
}

bool Same(const std::vector<GreedyMeshBatch> &a, const std::vector<GreedyMeshBatch> &b)
{
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i].blockId != b[i].blockId || a[i].Transparent != b[i].Transparent ||
        a[i].AlphaCutout != b[i].AlphaCutout || a[i].indices != b[i].indices ||
        a[i].vertices.size() != b[i].vertices.size() ||
        std::memcmp(a[i].vertices.data(), b[i].vertices.data(),
                    a[i].vertices.size() * sizeof(GreedyMeshVertex)) != 0)
      return false;
  return true;
}

std::vector<GreedyQuad> Input(size_t faces, size_t materials, bool fluids = false)
{
  std::vector<GreedyQuad> input;
  input.reserve(faces);
  for (size_t i = 0; i < faces; ++i)
  {
    GreedyQuad q;
    q.Id = static_cast<BlockId>(0x8000 + i % materials);
    q.axis = int(i % 3);
    q.faceSign = i % 2 ? 1 : -1;
    q.slice = int((i / 6) % CHUNK_SIZE);
    q.u = int((i / 96) % CHUNK_SIZE);
    q.v = int((i / 1536) % CHUNK_SIZE);
    q.width = int(1 + i % 3);
    q.height = int(1 + i % 2);
    q.LightPacked = uint8_t(i);
    if (fluids && i % 7 == 0) { q.FluidPacked = 0x10; q.FluidSurface = 1; }
    input.push_back(q);
  }
  return input;
}

size_t DoubleSided(const std::vector<GreedyQuad> &quads)
{
  return std::count_if(quads.begin(), quads.end(), [](const auto &q) {
    return q.FluidPacked != 0 && q.axis == 1;
  });
}

void RunCase(const char *name, UBlockRegistry &registry,
             const std::vector<GreedyQuad> &input, size_t materials, bool refuse)
{
  const glm::ivec3 coord(-8, -4, 3);
  const auto expected = Previous(input, registry, coord);
  const auto immutable = input;
  const auto upper = GreedyFaceBatchRequestedHeap(input.size(), materials, DoubleSided(input));
  Require(upper.supported, "known batch source profile");
  size_t attempts = 0, peak = 0, previous_peak = 0;
  {
    observation::Scope observed;
    {
      std::vector<GreedyMeshBatch> output;
      Require(BuildGreedyFaceBatches(input, registry, coord, output), "nonempty batch input");
      Require(Same(output, expected), "full vertices, indices, material flags and batch order match old path");
      for (const auto &batch : output)
        Require(batch.vertices.capacity() == batch.vertices.size() &&
                    batch.indices.capacity() == batch.indices.size(), "exact stream capacities");
      attempts = observation::State.attempts;
      peak = observation::State.peak;
      Require(peak <= upper.additional_peak, "material batching fits source upper");
    }
    Require(!observation::State.live && !observation::State.blocks, "batch candidate retirement0");
  }
  if (materials == 1)
  {
    observation::Scope observed;
    { const auto output = Previous(input, registry, coord); previous_peak = observation::State.peak; }
    Require(!observation::State.live && peak < previous_peak, "exact reservations reduce old single-material growth peak");
  }
  size_t refused = 0;
  if (refuse)
  {
    // A retained old candidate and its vector capacity are outside the new
    // epoch. Even refusal of the final output-array reservation preserves it.
    const auto old_input = Input(1, 1);
    const auto old_expected = Previous(old_input, registry, coord);
    size_t replacement_attempts = 0;
    {
      auto output = Previous(old_input, registry, coord);
      observation::Scope observed;
      BuildGreedyFaceBatches(input, registry, coord, output);
      replacement_attempts = observation::State.attempts;
      std::vector<GreedyMeshBatch>().swap(output);
      Require(!observation::State.live && !observation::State.blocks, "replacement retirement0");
    }
    for (size_t cutoff = 0; cutoff < replacement_attempts; ++cutoff)
    {
      auto output = Previous(old_input, registry, coord);
      const auto *old_data = output.data();
      const auto old_capacity = output.capacity();
      observation::Scope observed(cutoff);
      bool caught = false;
      try { BuildGreedyFaceBatches(input, registry, coord, output); }
      catch (const std::bad_alloc &) { caught = true; }
      const auto state = observation::State;
      observation::State.fail_after = SIZE_MAX;
      Require(caught && state.attempts == cutoff + 1 && state.refusals == 1 &&
                  !state.live && !state.blocks, "actual batch allocation refusal retires candidate0");
      Require(output.data() == old_data && output.capacity() == old_capacity && Same(output, old_expected),
              "refusal preserves exact prior output and capacity");
      Require(input.data() != immutable.data() && input.size() == immutable.size() &&
                  std::memcmp(input.data(), immutable.data(), input.size() * sizeof(GreedyQuad)) == 0,
              "refusal preserves input bytes");
      Require(BuildGreedyFaceBatches(input, registry, coord, output) && Same(output, expected),
              "same-owner replacement retry matches original result");
      std::vector<GreedyMeshBatch>().swap(output);
      Require(!observation::State.live && !observation::State.blocks, "retry result retirement0");
      ++refused;
    }
  }
  std::cout << "face_batch_storage case=" << name << " faces=" << input.size()
            << " materials=" << materials << " double_sided=" << DoubleSided(input)
            << " attempts=" << attempts << " peak=" << peak << " upper=" << upper.additional_peak
            << " previous_peak=" << previous_peak << " refusal_prefixes=" << refused << '\n';
}

void RunExtractMergeJoin(UBlockRegistry &registry)
{
  ChunkMeshSnapshot snapshot;
  snapshot.coord = {-8, -4, 3};
  snapshot.light_packed.fill(0xb7);
  snapshot.paddedLight.fill(0xb7);
  snapshot.shellNeighborState.fill(static_cast<uint8_t>(NeighborLoadState::Air));
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        if ((x + y + z) % 2 == 0)
          snapshot.blocks[x + CHUNK_SIZE * y + CHUNK_SIZE * CHUNK_SIZE * z] = 0x8000;
  const auto faces = ExtractOpaqueFacesCpu(snapshot, registry);
  const auto merged = MergeOpaqueQuadsStrict(faces);
  const auto expected = Previous(merged, registry, snapshot.coord);
  Require(faces.size() == kMaxExtractedFaceQuads / 2 && merged.size() == faces.size(),
          "authored checkerboard retains separated faces through strict merge");
  const auto extract = GpuFaceExtractRequestedHeap(faces.size(), true);
  const auto merge = GpuFaceMergeRequestedHeap(faces.size(), 6 * size_t{CHUNK_SIZE});
  const auto batches = GreedyFaceBatchRequestedHeap(merged.size(), 1);
  const auto upper = std::max({extract.extraction_peak,
      extract.retained_quads + merge.additional_peak,
      merge.output_quads + batches.additional_peak});
  size_t peak = 0;
  {
    observation::Scope observed;
    {
      auto quads = ExtractOpaqueFacesCpu(snapshot, registry);
      quads = MergeOpaqueQuadsStrict(quads);
      Require(quads.capacity() == faces.size(), "merged output keeps original exact reserve capacity");
      std::vector<GreedyMeshBatch> output;
      BuildGreedyFaceBatches(quads, registry, snapshot.coord, output);
      Require(Same(output, expected), "joined extract/merge/batch chain preserves full output");
      peak = observation::State.peak;
      Require(peak == upper, "phase join counts live quad backing once and matches requested peak");
    }
    Require(!observation::State.live && !observation::State.blocks, "joined chain retirement0");
  }
  std::cout << "face_batch_join faces=" << faces.size() << " snapshot_inline=" << sizeof(snapshot)
            << " retained_merged_quads=" << merge.output_quads << " batch_additional=" << batches.additional_peak
            << " peak=" << peak << " upper=" << upper << " catalog_and_snapshot_owners=separate\n";
}

void RunPinnedCatalog(UBlockRegistry &registry,
                      const std::shared_ptr<UBlockDefinitionStorage> &definitions)
{
  const auto input = Input(18, 3);
  const glm::ivec3 coord(-8, -4, 3);
  const auto pin = registry.GetDefinitionsCatalogSnapshot();
  const auto expected = Previous(input, registry, coord);
  std::unordered_map<BlockId, BlockDefinition> values;
  std::unordered_map<std::string, BlockId> names;
  for (unsigned i = 0; i < 3; ++i)
  {
    BlockDefinition value;
    value.Name = "replacement_" + std::to_string(i);
    value.Physics = BlockPhysicsProfile::Solid();
    value.Render.Transparent = i % 3 != 1;
    value.Render.Style = i % 3 != 2 ? BlockRenderStyle::Cutout : BlockRenderStyle::UCube;
    const auto id = static_cast<BlockId>(0x8000 + i);
    names.emplace(value.Name, id); values.emplace(id, std::move(value));
  }
  definitions->ReplaceAll(std::move(values), std::move(names));
  Require(registry.GetDefinitionsCatalogSnapshot() != pin, "live catalog actually changed");
  std::vector<GreedyMeshBatch> pinned, live;
  BuildGreedyFaceBatches(input, registry, coord, pinned, pin.get());
  BuildGreedyFaceBatches(input, registry, coord, live);
  Require(Same(pinned, expected) && !Same(live, expected),
          "explicit catalog pin selects captured material flags independently of changed live definitions");
  std::cout << "face_batch_catalog pinned_flags=preserved live_changed=1 PASS\n";
}
} // namespace

int main()
{
  try
  {
    auto definitions = std::make_shared<cutum::UBlockDefinitionStorage>();
    std::unordered_map<cutum::BlockId, cutum::BlockDefinition> values;
    std::unordered_map<std::string, cutum::BlockId> names;
    for (unsigned i = 0; i < 4096; ++i)
    {
      cutum::BlockDefinition value;
      value.Name = "batch_" + std::to_string(i);
      value.Physics = cutum::BlockPhysicsProfile::Solid();
      value.Render.Transparent = i % 3 == 1;
      value.Render.Style = i % 3 == 2 ? cutum::BlockRenderStyle::Cutout : cutum::BlockRenderStyle::UCube;
      const auto id = static_cast<cutum::BlockId>(0x8000 + i);
      names.emplace(value.Name, id); values.emplace(id, std::move(value));
    }
    definitions->ReplaceAll(std::move(values), std::move(names));
    cutum::UBlockRegistry registry(nullptr, definitions);
    Require(!cutum::GreedyFaceBatchRequestedHeap(cutum::kMaxExtractedFaceQuads + 1, 1).supported &&
                !cutum::GreedyFaceBatchRequestedHeap(1, 2).supported &&
                !cutum::GreedyFaceBatchRequestedHeap(1, 1, 2).supported,
            "unknown batch input domains are not claimed");
    if (!cutum::StlSourceStorage::SupportedProfile())
    { std::cout << "greedy_face_batch_storage_test: UNSUPPORTED source profile\n"; return 77; }
    RunCase("one_material", registry, Input(cutum::kMaxExtractedFaceQuads, 1), 1, true);
    RunCase("4096_materials", registry, Input(cutum::kMaxExtractedFaceQuads, 4096), 4096, false);
    RunCase("aligned_streams", registry, Input(750, 3), 3, true);
    RunCase("rehash9", registry, Input(54, 9), 9, true);
    RunCase("rehash65_fluid_compat", registry, Input(390, 65, true), 65, true);
    RunExtractMergeJoin(registry);
    RunPinnedCatalog(registry, definitions);
    std::cout << "greedy_face_batch_storage_test: PASS\n";
    return 0;
  }
  catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
