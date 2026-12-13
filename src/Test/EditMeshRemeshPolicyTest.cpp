#include "World/Mesh/EditMeshRemeshPolicy.h"

#include <cstdlib>
#include <climits>
#include <iostream>
#include <string>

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
  using cutum::EditMeshRemeshInput;
  using cutum::EvaluateEditMeshRemesh;

  {
    const std::vector<glm::ivec3> blocks{{-1,47,-1},{0,47,-1},{-1,47,0},{800,80,800}};
    const auto expected = cutum::CollectEditRemeshChunkCoords(blocks,true,false);
    for (int tick = 0; tick < 2; ++tick)
    {
      cutum::PhysicsEditInvalidations batch;
      auto pending = expected;
      int repeated = 0;
      for (auto block : blocks)
        for (auto section : cutum::CollectEditRemeshChunkCoords({block},true,false))
          if (batch.NeedsInvalidation(section))
            Expect(pending.erase(section) == 1, "duplicate or unexpected invalidation");
          else
            ++repeated;
      Expect(pending.empty() && repeated > 0, "physics tick must cover the exact section union");
    }
    cutum::PhysicsEditInvalidations full;
    for (int x = 0; x < 512; ++x)
      Expect(full.NeedsInvalidation({x,0,0}), "capacity must never hide a new section");
    Expect(!full.NeedsInvalidation({0,0,0}), "retain the first invalidation at capacity");
  }

  {
    EditMeshRemeshInput in;
    in.BlockPositions = {{8, 64, 8}};
    in.SyncNeighborChunks = true;
    in.SyncLightRing = false;
    in.AsyncMeshing = true;
    in.GreedyMeshing = true;
    in.HasRegistry = true;
    in.ImmediateChunkCap = 9;
    const auto d = EvaluateEditMeshRemesh(in);
    Expect(!d.ImmediateChunks.empty(), "edit has immediate chunks");
    Expect(static_cast<int>(d.ImmediateChunks.size()) <= 9,
           "immediate within cap");
  }

  {
    EditMeshRemeshInput in;
    in.BlockPositions = {{8, 64, 8}};
    in.SyncNeighborChunks = true;
    in.SyncLightRing = true;
    in.AsyncMeshing = true;
    in.GreedyMeshing = true;
    in.HasRegistry = true;
    in.ImmediateChunkCap = 9;
    const auto d = EvaluateEditMeshRemesh(in);
    Expect(static_cast<int>(d.ImmediateChunks.size()) == 9,
           "immediate exactly capped at 9 with light ring");
    Expect(!d.DirtyChunks.empty(), "overflow goes dirty");
  }

  {
    EditMeshRemeshInput in;
    in.BlockPositions = {{8, 64, 8}};
    in.HasRegistry = false;
    in.AsyncMeshing = true;
    in.GreedyMeshing = true;
    const auto d = EvaluateEditMeshRemesh(in);
    Expect(d.ImmediateChunks.empty(), "no registry => no immediate");
    Expect(!d.DirtyChunks.empty(), "no registry => dirty");
  }

  {
    EditMeshRemeshInput in;
    in.BlockPositions = {{8, 64, 8}};
    in.SyncNeighborChunks = true;
    in.SyncLightRing = true;
    in.AsyncMeshing = true;
    in.GreedyMeshing = true;
    in.HasRegistry = true;
    in.ImmediateChunkCap = 9;
    in.PreferGpuStorePatch = true;
    const auto d = EvaluateEditMeshRemesh(in);
    Expect(d.ImmediateChunks.size() == 7,
           "gpu patch: center + 6 face neighbors immediate");
    Expect(!d.DirtyChunks.empty(), "gpu patch: light ring dirty");
  }

  {
    // Face neighbors Immediate under PreferGpuStorePatch (seam fix).
    EditMeshRemeshInput in;
    in.BlockPositions = {{8, 64, 8}};
    in.SyncNeighborChunks = true;
    in.SyncLightRing = false;
    in.AsyncMeshing = true;
    in.GreedyMeshing = true;
    in.HasRegistry = true;
    in.ImmediateChunkCap = 9;
    in.PreferGpuStorePatch = true;
    const auto d = EvaluateEditMeshRemesh(in);
    Expect(d.ImmediateChunks.size() == 7,
           "gpu patch without light ring: center + 6 face neighbors");
  }

  {
    // Real seam neighbors precede unrelated face neighbors at a chunk edge.
    EditMeshRemeshInput in;
    in.BlockPositions = {{16, 66, 8}};
    in.SyncNeighborChunks = true;
    in.AsyncMeshing = true;
    in.GreedyMeshing = true;
    in.HasRegistry = true;
    in.ImmediateChunkCap = 2;
    in.PreferGpuStorePatch = true;
    const auto d = EvaluateEditMeshRemesh(in);
    Expect(d.ImmediateChunks.size() == 2, "boundary edit: center + seam");
    Expect(d.ImmediateChunks.size() > 1 &&
               d.ImmediateChunks[1] == glm::ivec3(0, 4, 0),
           "boundary edit: -X seam neighbor prioritized");
  }

  {
    // An edge edit admits the center and both actually affected seam slices.
    EditMeshRemeshInput in;
    in.BlockPositions = {{16, 64, 8}};
    in.SyncNeighborChunks = true;
    in.AsyncMeshing = true;
    in.GreedyMeshing = true;
    in.HasRegistry = true;
    in.ImmediateChunkCap = 3;
    in.PreferGpuStorePatch = true;
    const auto d = EvaluateEditMeshRemesh(in);
    Expect(d.ImmediateChunks.size() == 3, "edge edit: center + two seams");
    Expect(d.ImmediateChunks.size() > 2 &&
               d.ImmediateChunks[1] == glm::ivec3(0, 4, 0) &&
               d.ImmediateChunks[2] == glm::ivec3(1, 3, 0),
           "edge edit: both seam neighbors prioritized");
  }

  for (int axis = 0; axis < 3; ++axis)
    for (int edge : {INT_MIN, INT_MAX})
      for (int inward : {0, 1})
      {
        glm::ivec3 pos(8);
        pos[axis] = edge == INT_MIN ? edge + inward : edge - inward;
        const auto center = cutum::detail::EditWorldToChunk(pos);
        Expect(cutum::CollectEditBoundaryNeighborChunks({pos}).empty(),
               "signed endpoint cannot cross the world boundary");
        for (bool patch : {false,true})
          for (bool ring : {false,true})
          {
            EditMeshRemeshInput input;
            input.BlockPositions = {pos,pos};
            input.SyncNeighborChunks = true;
            input.PreferGpuStorePatch = patch;
            input.SyncLightRing = ring;
            const auto result = EvaluateEditMeshRemesh(input);
            const size_t count = result.ImmediateChunks.size() + result.DirtyChunks.size();
            Expect(count == (ring ? 18u : patch ? 6u : 1u), "clipped edit footprint");
            for (auto list : {&result.ImmediateChunks,&result.DirtyChunks})
              for (auto key : *list)
                for (int i=0;i<3;++i)
                {
                  const auto origin = int64_t(key[i])*cutum::CHUNK_SIZE;
                  Expect(origin>=INT_MIN && origin+cutum::CHUNK_SIZE-1<=INT_MAX &&
                         std::abs(int64_t(key[i])-center[i])<=1,"no opposite-edge mesh");
                }
          }
      }

  for (int block : {-17,-16,-1,0,15,16})
  {
    const glm::ivec3 p(block);
    const auto faces = cutum::CollectEditBoundaryNeighborChunks({p});
    Expect(faces.size()==3 && cutum::CollectEditRemeshChunkCoords({p},true,false).size()==4,
           "valid signed corners retain three seams");
  }
  if (gFails != 0)
  {
    std::cerr << "edit_mesh_remesh_policy_test: " << gFails << " failures\n";
    return 1;
  }
  std::cout << "edit_mesh_remesh_policy_test: ok\n";
  return 0;
}
