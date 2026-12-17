#pragma once
#include "World/Streaming/BoundarySpatialDomain.h"
#include "Test/BoundaryRepairEnvelopeFixture.h"
#include <climits>

namespace cutum
{
inline BoundaryRepairEnvelopeProbe::Json BoundaryRepairEnvelopeProbe::RunSpatial()
{
  using D = BoundarySpatialDomain;
  Json rows = Json::array();
  for (int x : {INT_MIN, INT_MIN + 1, -1, 0, INT_MAX - 1, INT_MAX})
    for (int y : {INT_MIN, -1, 0, INT_MAX})
      for (int z : {INT_MIN, INT_MIN + 1, 0, INT_MAX - 1, INT_MAX})
      {
        const glm::ivec3 input{x, y, z};
        std::vector<glm::ivec3> changed{input};
        const auto dep = D::Dependencies(changed).value();
        const auto face = D::FaceFront(input);
        Json bands = Json::array();
        for (bool neighbors : {false, true})
        {
          uint64_t fluid = 0;
          ForEachHorizontalRepairColumn(input, neighbors, [&](glm::ivec3){ ++fluid; });
          Require(fluid == D::FluidColumns(input, neighbors).columns, "fluid projection");
          for (int high : {-34, -33, -32, 15, 16, 319})
          {
            uint64_t calls = 0;
            ForEachSeamedRepairSlice(input, -33, high, neighbors, [&](glm::ivec3){ ++calls; });
            const auto band = D::Seamed(input, -33, high, neighbors);
            Require(band.sections == calls && band.visits == calls, "actual seam count");
            bands.push_back({neighbors, high, band.columns, calls});
          }
        }
        changed.push_back(input);
        const auto both = D::Add(dep, dep).value();
        const auto batch = D::Dependencies(changed).value();
        Require(both.sections <= batch.sections && both.dependency == 2 * dep.sections &&
                both.stale_light == both.dependency, "overlap");
        rows.push_back({{"xyz",{x,y,z}},{"columns",dep.columns},{"sections",dep.sections},
                        {"bands",bands},{"face",{face.columns,face.sections,face.visits,face.dependency}}});
      }
  UChunkEmergeCoordinator owner;
  Require(!D::FaceDrain(owner, 5).value().attempts, "empty");
  owner.EnqueueFaceDebtRepair({INT_MAX, INT_MIN, INT_MAX});
  owner.EnqueueFaceDebtRepair({INT_MAX, INT_MIN, INT_MAX});
  const auto single = D::FaceDrain(owner, INT_MAX).value();
  owner.EnqueueFaceDebtRepair({0,0,0});
  const auto paused = D::FaceDrain(owner, 0).value();
  const auto drain = D::FaceDrain(owner, 8).value();
  owner.PendingFaceDebtRepairSet_.erase({0,0,0});
  Require(!D::FaceDrain(owner, 8), "missing membership");
  Require(!D::BatchUpper(UINT64_MAX / 26 + 1) && D::BatchUpper(UINT64_MAX / 26) &&
          D::Dependencies({}).value().sections == 0, "batch limit");
  auto max = D::Bounds{UINT64_MAX,UINT64_MAX,UINT64_MAX,UINT64_MAX,UINT64_MAX};
  for (const auto delta : {D::Bounds{1},D::Bounds{0,1},D::Bounds{0,0,1},
                           D::Bounds{0,0,0,1},D::Bounds{0,0,0,0,1}})
    Require(!D::Add(max,delta),"sum overflow");
  const auto direct = D::Direct({INT_MIN,INT_MAX,0});
  Require(direct.columns == 1 && direct.sections == 1 && direct.dependency == 1, "direct");
  return {{"rows",rows},{"full_signed",D::Seamed({0,0,0},INT_MIN,INT_MAX,true).sections},
          {"front",{single.retained,single.attempts,single.transient_fronts,single.touched.visits}},
          {"paused",{paused.retained,paused.attempts,paused.transient_fronts}},
          {"drain",{drain.retained,drain.attempts,drain.transient_fronts,drain.touched.visits}},
          {"status","PASS_SPATIAL_INPUTS_ONLY"}};
}
}
