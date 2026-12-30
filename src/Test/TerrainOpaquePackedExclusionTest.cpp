#include "Render/Engine/OpaquePackedExclusion.h"

#include <cstdlib>
#include <iostream>

using cutum::FilterPackedOpaqueFallback;
using cutum::GpuPackedChunkRef;
using cutum::GreedyGpuBatch;
using cutum::GreedyGpuPassCache;
using cutum::HasExecutableOpaqueMdiBatch;

namespace
{

int gFailures = 0;

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [terrain_opaque_packed_exclusion_test]: " << msg
              << std::endl;
    ++gFailures;
  }
}

GreedyGpuBatch MakePooledBatch(glm::ivec3 coord, int indexCount)
{
  GreedyGpuBatch b{};
  b.chunkCoord = coord;
  b.pooled = true;
  b.indexCountGl = indexCount;
  return b;
}

GreedyGpuBatch MakeStandaloneBatch(glm::ivec3 coord, GLuint vbo, GLuint ebo,
                                   int indexCount)
{
  GreedyGpuBatch b{};
  b.chunkCoord = coord;
  b.pooled = false;
  b.vbo = vbo;
  b.ebo = ebo;
  b.indexCountGl = indexCount;
  return b;
}

} // namespace

int main()
{
  GreedyGpuPassCache opaque{};
  opaque.poolVbo = 101;
  opaque.poolEbo = 102;
  opaque.batches.push_back(MakePooledBatch({0, 0, 0}, 36));
  opaque.batches.push_back(MakeStandaloneBatch({1, 0, 0}, 201, 202, 24));
  // Non-executable stale batch records must NOT suppress packed fallback.
  opaque.batches.push_back(MakePooledBatch({2, 0, 0}, 0));
  opaque.batches.push_back(MakeStandaloneBatch({3, 0, 0}, 0, 204, 18));

  GreedyGpuPassCache cutout{};
  cutout.poolVbo = 301;
  cutout.poolEbo = 302;
  cutout.batches.push_back(MakePooledBatch({-1, 0, 0}, 12));

  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {0, 0, 0}),
         "pooled opaque MDI batch is executable");
  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {1, 0, 0}),
         "standalone opaque MDI batch is executable");
  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {-1, 0, 0}),
         "pooled cutout MDI batch is executable");
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {2, 0, 0}),
         "zero-index MDI record is not executable");
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {3, 0, 0}),
         "zero-VBO standalone MDI record is not executable");
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {4, 0, 0}),
         "absent chunk has no executable MDI batch");

  std::vector<GpuPackedChunkRef> packedRefs{
      GpuPackedChunkRef{{0, 0, 0}, 1},  // owned by pooled opaque MDI -> exclude
      GpuPackedChunkRef{{1, 0, 0}, 2},  // owned by standalone MDI -> exclude
      GpuPackedChunkRef{{-1, 0, 0}, 3}, // owned by cutout MDI -> exclude
      GpuPackedChunkRef{{2, 0, 0}, 4},  // stale zero-index MDI -> keep packed
      GpuPackedChunkRef{{3, 0, 0}, 5},  // stale zero-VBO MDI -> keep packed
      GpuPackedChunkRef{{4, 0, 0}, 6},  // no MDI -> keep packed
      GpuPackedChunkRef{{20, 0, 0}, 7}, // outside packed radius -> exclude
  };

  const auto activeResult = FilterPackedOpaqueFallback(
      packedRefs, opaque, cutout, {0, 0, 0}, /*packed_radius=*/6,
      /*mdi_active_with_opaque_draw=*/true);
  Expect(activeResult.DrawRefs.size() == 3,
         "keeps exactly the 3 near chunks without executable MDI");
  Expect(activeResult.DrawRefs[0].chunkCoord == glm::ivec3(2, 0, 0) &&
             activeResult.DrawRefs[1].chunkCoord == glm::ivec3(3, 0, 0) &&
             activeResult.DrawRefs[2].chunkCoord == glm::ivec3(4, 0, 0),
         "preserves order of non-MDI packed chunks");
  Expect(activeResult.WithoutMdiResidentCount == 3,
         "counts packed chunks drawn without MDI residency when MDI active");
  Expect(activeResult.DualBackendSameCoordCount == 0,
         "zero dual-backend overlap after mutual exclusion");

  const auto inactiveResult = FilterPackedOpaqueFallback(
      packedRefs, opaque, cutout, {0, 0, 0}, /*packed_radius=*/6,
      /*mdi_active_with_opaque_draw=*/false);
  Expect(inactiveResult.DrawRefs.size() == 3,
         "same mutual-exclusion set when MDI draw list is inactive");
  Expect(inactiveResult.WithoutMdiResidentCount == 0,
         "does not increment WithoutMdiResidentCount when MDI inactive");
  Expect(inactiveResult.DualBackendSameCoordCount == 0,
         "zero dual-backend overlap when MDI inactive");

  // Missing pool buffers invalidate pooled batches so packed fallback stays live.
  opaque.poolVbo = 0;
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {0, 0, 0}),
         "pooled batch with poolVbo==0 cannot suppress packed fallback");
  const auto brokenPoolResult = FilterPackedOpaqueFallback(
      {GpuPackedChunkRef{{0, 0, 0}, 1}}, opaque, cutout, {0, 0, 0}, 4, true);
  Expect(brokenPoolResult.DrawRefs.size() == 1,
         "packed fallback survives when MDI pool VBO is missing");

  // Indexed O(1) resident-coord path parity & live pool invalidation (T17).
  opaque.poolVbo = 101;
  opaque.publicationVersion = 7;
  cutout.publicationVersion = 3;
  opaque.RebuildExecutableCoordIndex();
  cutout.RebuildExecutableCoordIndex();
  Expect(opaque.IsExecutableCoordIndexFresh() &&
             cutout.IsExecutableCoordIndexFresh(),
         "executable coord index is fresh after rebuild");
  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {0, 0, 0}),
         "indexed pooled opaque MDI batch is executable");
  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {1, 0, 0}),
         "indexed standalone opaque MDI batch is executable");
  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {-1, 0, 0}),
         "indexed pooled cutout MDI batch is executable");
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {2, 0, 0}),
         "indexed zero-index MDI record is not executable");
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {3, 0, 0}),
         "indexed zero-VBO standalone MDI record is not executable");
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {4, 0, 0}),
         "indexed absent chunk has no executable MDI batch");

  cutum::PackedOpaqueExclusionResult reused{};
  cutum::FilterPackedOpaqueFallbackInto(reused, packedRefs, opaque, cutout,
                                        {0, 0, 0}, 6, true);
  Expect(reused.DrawRefs.size() == 3 && reused.WithoutMdiResidentCount == 3 &&
             reused.DualBackendSameCoordCount == 0,
         "indexed FilterPackedOpaqueFallbackInto matches unindexed result");
  const size_t preservedCapacity = reused.DrawRefs.capacity();
  // Pool handle loss invalidates pooled coords in O(1) without index rebuild.
  opaque.poolEbo = 0;
  Expect(!HasExecutableOpaqueMdiBatch(opaque, cutout, {0, 0, 0}),
         "indexed pooled batch invalidated when poolEbo becomes 0");
  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {1, 0, 0}),
         "indexed standalone batch remains executable when poolEbo is 0");
  cutum::FilterPackedOpaqueFallbackInto(reused, packedRefs, opaque, cutout,
                                        {0, 0, 0}, 6, true);
  Expect(reused.DrawRefs.size() == 4 && reused.DrawRefs[0].chunkCoord == glm::ivec3(0, 0, 0),
         "reused output buffer reflects pool invalidation cleanly");
  Expect(reused.DrawRefs.capacity() >= preservedCapacity,
         "reused output buffer retains capacity across calls");

  // Direct mutation invalidates the index safely so callers cannot read stale sets.
  opaque.poolEbo = 102;
  opaque.batches.push_back(MakePooledBatch({4, 0, 0}, 18));
  Expect(!opaque.IsExecutableCoordIndexFresh(),
         "direct batch append invalidates executable coord index");
  Expect(HasExecutableOpaqueMdiBatch(opaque, cutout, {4, 0, 0}),
         "fallback scan sees directly appended batch");

  // Scale check: 2000 MDI batches vs 2000 packed refs with fresh O(1) index.
  GreedyGpuPassCache largeOpaque{};
  GreedyGpuPassCache largeCutout{};
  largeOpaque.poolVbo = 11;
  largeOpaque.poolEbo = 12;
  largeCutout.poolVbo = 13;
  largeCutout.poolEbo = 14;
  std::vector<GpuPackedChunkRef> largePacked;
  largeOpaque.batches.reserve(1000);
  largeCutout.batches.reserve(1000);
  largePacked.reserve(2500);
  for (int i = 0; i < 1000; ++i)
  {
    largeOpaque.batches.push_back(MakePooledBatch({i % 32, 0, i / 32}, 36));
    largeCutout.batches.push_back(MakePooledBatch({i % 32, 1, i / 32}, 24));
  }
  largeOpaque.RebuildExecutableCoordIndex();
  largeCutout.RebuildExecutableCoordIndex();
  for (int i = 0; i < 1000; ++i)
  {
    largePacked.push_back(GpuPackedChunkRef{{i % 32, 0, i / 32}, i});
    largePacked.push_back(GpuPackedChunkRef{{i % 32, 1, i / 32}, i});
  }
  for (int i = 0; i < 500; ++i)
  {
    largePacked.push_back(GpuPackedChunkRef{{i % 32, 2, i / 32}, i});
  }
  cutum::FilterPackedOpaqueFallbackInto(reused, largePacked, largeOpaque,
                                        largeCutout, {16, 0, 16}, 64, true);
  Expect(reused.DrawRefs.size() == 500 &&
             reused.WithoutMdiResidentCount == 500 &&
             reused.DualBackendSameCoordCount == 0,
         "large-scale O(1) indexed exclusion keeps only the 500 non-MDI refs");

  if (gFailures != 0)
  {
    std::cerr << gFailures << " failure(s)" << std::endl;
    return 1;
  }
  std::cout << "terrain_opaque_packed_exclusion_test: PASS" << std::endl;
  return 0;
}
