#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Mesh/GreedyMesher.h"
#include "World/Chunks/Chunk.h"
#include "World/Collision/VoxelDdaTraversal.h"
#include "World/Core/BlockWorld.h"
#include "World/Environment/CreatureSpatialIndex.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Sampling/BiomeSampler.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <iomanip>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{

using Clock = std::chrono::steady_clock;

struct BenchResult
{
  std::string Name;
  uint64_t Iterations{0};
  double TotalMs{0.0};
  double PerIterUs{0.0};
  uint64_t Checksum{0};
};

std::shared_ptr<cutum::UBlockDefinitionStorage> MakeBenchDefinitions()
{
  auto defs = std::make_shared<cutum::UBlockDefinitionStorage>();
  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> by_id;
  std::unordered_map<std::string, cutum::BlockId> by_name;
  auto add = [&](cutum::BlockId id, const char *name, bool solid,
                 bool transparent, uint8_t emission,
                 cutum::BlockRenderStyle style)
  {
    cutum::BlockDefinition def{};
    def.Id = id;
    def.Name = name;
    def.Physics = cutum::BlockPhysicsProfile::Solid();
    if (!solid)
    {
      def.Physics.Movement.Occupancy = 0.0f;
    }
    def.Render.Transparent = transparent;
    def.Render.Style = style;
    def.Lighting.Emission = emission;
    by_id.emplace(id, def);
    by_name.emplace(name, id);
  };
  add(1, "stone", true, false, 0, cutum::BlockRenderStyle::UCube);
  add(2, "dirt", true, false, 0, cutum::BlockRenderStyle::UCube);
  add(3, "grass", true, false, 0, cutum::BlockRenderStyle::UCube);
  add(4, "leaves", true, true, 0, cutum::BlockRenderStyle::Cutout);
  add(5, "torch", false, true, 14, cutum::BlockRenderStyle::Cross);
  add(6, "glass", true, true, 0, cutum::BlockRenderStyle::UCube);
  defs->ReplaceAll(std::move(by_id), std::move(by_name));
  return defs;
}

BenchResult BenchBlockRegistry(const cutum::UBlockRegistry &registry)
{
  constexpr uint64_t kIters = 1'000'000;
  uint64_t checksum = 0;
  const auto t0 = Clock::now();
  for (uint64_t i = 0; i < kIters; ++i)
  {
    const cutum::BlockId id = static_cast<cutum::BlockId>((i % 6u) + 1u);
    checksum += registry.IsSolid(id) ? 1u : 0u;
    checksum += registry.IsTransparent(id) ? 2u : 0u;
    checksum += static_cast<uint64_t>(registry.GetRenderStyle(id));
    checksum += static_cast<uint64_t>(registry.GetLightEmission(id));
  }
  const double ms =
      std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  return {"BlockRegistryLookup", kIters, ms, (ms * 1000.0) / kIters, checksum};
}

BenchResult BenchBiomeSampler()
{
  cutum::WorldGenTuning tuning{};
  constexpr uint32_t kSeed = 12345u;
  constexpr int kGrid = 32;
  constexpr int kPasses = 4;
  constexpr uint64_t kIters = static_cast<uint64_t>(kGrid * kGrid * kPasses);
  uint64_t checksum = 0;
  const auto t0 = Clock::now();
  for (int pass = 0; pass < kPasses; ++pass)
  {
    for (int z = 0; z < kGrid; ++z)
    {
      for (int x = 0; x < kGrid; ++x)
      {
        const auto weights = cutum::BlendedBiomeWeights(
            x * 4 + pass * 17, z * 4 - pass * 13, 72 + ((x + z) & 15), 62, 256,
            kSeed, tuning, {}, 2);
        checksum += static_cast<uint64_t>(weights.entries.size());
        checksum += static_cast<uint64_t>(cutum::DominantBiome(weights));
      }
    }
  }
  const double ms =
      std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  return {"BiomeSamplerBlendedWeights", kIters, ms, (ms * 1000.0) / kIters,
          checksum};
}

void PopulateBenchmarkTerrain(cutum::UBlockWorld &world)
{
  for (int cx = -1; cx <= 1; ++cx)
  {
    for (int cz = -1; cz <= 1; ++cz)
    {
      for (int lx = 0; lx < cutum::CHUNK_SIZE; ++lx)
      {
        for (int lz = 0; lz < cutum::CHUNK_SIZE; ++lz)
        {
          const int wx = cx * cutum::CHUNK_SIZE + lx;
          const int wz = cz * cutum::CHUNK_SIZE + lz;
          const int surface = 10 + ((wx * 3 + wz * 5) & 7);
          for (int y = 0; y <= surface; ++y)
          {
            cutum::BlockId id = 1;
            if (y == surface)
              id = 3;
            else if (y >= surface - 2)
              id = 2;
            else if (((wx + y + wz) & 15) == 0 && y > 2 && y < surface - 2)
              id = cutum::BLOCK_AIR;
            if (id != cutum::BLOCK_AIR)
              world.SetBlock({wx, y, wz}, id);
          }
          if (((lx + lz) & 7) == 0)
            world.SetBlock({wx, surface + 1, wz}, 4);
        }
      }
    }
  }
  world.SetBlock({8, 12, 8}, 5); // emissive torch
}

BenchResult BenchGreedyMesher(const cutum::UBlockWorld &world,
                              cutum::UBlockRegistry &registry)
{
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const cutum::ChunkMeshSnapshot snap =
      cutum::ChunkMeshSnapshot::Capture(world, {0, 0, 0}, 1u);
  constexpr uint64_t kIters = 120;
  uint64_t checksum = 0;
  const auto t0 = Clock::now();
  for (uint64_t i = 0; i < kIters; ++i)
  {
    const auto quads =
        cutum::UGreedyMesher::BuildChunkMesh(snap, registry, catalog.get());
    checksum += quads.size();
  }
  const double ms =
      std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  return {"GreedyMesherBuildChunkMesh", kIters, ms, (ms * 1000.0) / kIters,
          checksum};
}

BenchResult BenchChunkRelight(const cutum::UBlockWorld &world,
                              const cutum::UBlockRegistry &registry)
{
  cutum::RelightJobSpec spec{};
  spec.block_positions = {{8, 12, 8}};
  spec.min_world_y = 0;
  spec.max_world_y = 47;
  spec.include_skylight = true;
  spec.include_block_light = true;
  spec.frontier_iterations = 2;
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();

  constexpr uint64_t kIters = 16;
  uint64_t checksum = 0;
  const auto t0 = Clock::now();
  for (uint64_t i = 0; i < kIters; ++i)
  {
    auto snapshot = cutum::UChunkRelightSnapshot::Capture(world, spec);
    snapshot.SetInputCatalog(catalog);
    const auto result = snapshot.Compute(registry);
    checksum += result.chunks.size() + result.sky_flood_work.propagated_cells +
                result.block_flood_work.propagated_cells;
  }
  const double ms =
      std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  return {"ChunkRelightSnapshotCompute", kIters, ms, (ms * 1000.0) / kIters,
          checksum};
}

BenchResult BenchVoxelDdaAndSpatialIndex()
{
  cutum::UCreatureSpatialIndex spatial;
  for (uint32_t i = 1; i <= 128; ++i)
  {
    const float x = static_cast<float>((i * 13u) % 64u);
    const float z = static_cast<float>((i * 29u) % 64u);
    spatial.Upsert(static_cast<cutum::CreatureId>(i), {x, 64.0f, z},
                   {0.4f, 0.9f, 0.4f});
  }
  constexpr uint64_t kIters = 4000;
  uint64_t checksum = 0;
  const auto t0 = Clock::now();
  for (uint64_t i = 0; i < kIters; ++i)
  {
    const float angle = static_cast<float>(i % 360u) * 0.0174532925f;
    const glm::vec3 dir = glm::normalize(
        glm::vec3(std::cos(angle), -0.15f, std::sin(angle)));
    cutum::TraverseVoxelRay(
        {8.5f, 18.5f, 8.5f}, dir, 48.0f,
        [&](glm::ivec3 cell)
        {
          checksum += static_cast<uint64_t>((cell.x ^ cell.y ^ cell.z) & 7);
          return cell.y <= 10;
        });
    const auto neighbors = spatial.QueryNeighbors(
        {static_cast<float>(i % 64u), 64.0f,
         static_cast<float>((i * 7u) % 64u)},
        12.0f, 0);
    checksum += neighbors.size();
  }
  const double ms =
      std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  return {"VoxelDdaAndCreatureSpatialIndex", kIters, ms, (ms * 1000.0) / kIters,
          checksum};
}

} // namespace

int main()
{
  const auto defs = MakeBenchDefinitions();
  cutum::UBlockRegistry registry(nullptr, defs);
  cutum::UBlockWorld world;
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3 coord)
                                   { return coord.y >= 2; });
  PopulateBenchmarkTerrain(world);

  const std::vector<BenchResult> results = {
      BenchBlockRegistry(registry),
      BenchBiomeSampler(),
      BenchGreedyMesher(world, registry),
      BenchChunkRelight(world, registry),
      BenchVoxelDdaAndSpatialIndex(),
  };

  nlohmann::json report = nlohmann::json::array();
  std::cout << std::left << std::setw(34) << "Kernel" << std::right
            << std::setw(10) << "Iters" << std::setw(12) << "Total(ms)"
            << std::setw(14) << "PerIter(us)" << std::setw(14) << "Checksum\n";
  for (const auto &r : results)
  {
    std::cout << std::left << std::setw(34) << r.Name << std::right
              << std::setw(10) << r.Iterations << std::setw(12) << std::fixed
              << std::setprecision(2) << r.TotalMs << std::setw(14)
              << std::setprecision(4) << r.PerIterUs << std::setw(14)
              << r.Checksum << "\n";
    if (r.Checksum == 0)
    {
      std::cerr << "FAIL: zero checksum for " << r.Name << "\n";
      return 1;
    }
    report.push_back({{"kernel", r.Name},
                      {"iterations", r.Iterations},
                      {"total_ms", r.TotalMs},
                      {"per_iter_us", r.PerIterUs},
                      {"checksum", r.Checksum}});
  }
  std::cout << "JSON: " << report.dump() << "\n";
  return 0;
}
