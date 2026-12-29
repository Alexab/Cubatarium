#include "Blocks/BlockCatalogQueries.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Test/TestSupport.h"
#include <atomic>
#include <cmath>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{

cutum::test::Expectations Expect;

cutum::BlockDefinition MakeStoneDef(cutum::BlockId id, const std::string &name)
{
  cutum::BlockDefinition def;
  def.Id = id;
  def.Name = name;
  def.Physics = cutum::BlockPhysicsProfile::Solid();
  def.Render.Transparent = false;
  def.Render.Style = cutum::BlockRenderStyle::UCube;
  def.Lighting.Emission = 0;
  def.Animation.FrameCount = 1;
  def.Animation.FrametimeTicks = 2;
  return def;
}

cutum::BlockDefinition MakeWaterDef(cutum::BlockId id, const std::string &name)
{
  cutum::BlockDefinition def;
  def.Id = id;
  def.Name = name;
  def.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
  def.Render.Transparent = true;
  def.Render.Style = cutum::BlockRenderStyle::Fluid;
  def.Render.FluidView.FogColor = glm::vec3(0.05f, 0.15f, 0.35f);
  def.Render.FluidView.FogEnd = 20.0f;
  def.Animation.FrameCount = 8;
  def.Animation.FrametimeTicks = 4;
  return def;
}

cutum::BlockDefinition MakeLavaDef(cutum::BlockId id, const std::string &name)
{
  cutum::BlockDefinition def;
  def.Id = id;
  def.Name = name;
  def.Physics = cutum::BlockPhysicsProfile::FromPreset("lava");
  def.Render.Transparent = true;
  def.Render.Style = cutum::BlockRenderStyle::Fluid;
  def.Render.FluidView.FogColor = glm::vec3(0.45f, 0.12f, 0.02f);
  def.Render.FluidView.FogEnd = 7.0f;
  def.Lighting.Emission = 15;
  def.Animation.FrameCount = 16;
  def.Animation.FrametimeTicks = 6;
  return def;
}

cutum::BlockDefinition MakeTorchDef(cutum::BlockId id, const std::string &name)
{
  cutum::BlockDefinition def;
  def.Id = id;
  def.Name = name;
  def.Physics = cutum::BlockPhysicsProfile::Solid();
  def.Physics.Movement.Occupancy = 0.0f;
  def.Physics.Floodable = true;
  def.Render.Transparent = true;
  def.Render.Style = cutum::BlockRenderStyle::Cross;
  def.Lighting.Emission = 14;
  return def;
}

cutum::BlockDefinition MakeSandDef(cutum::BlockId id, const std::string &name)
{
  cutum::BlockDefinition def;
  def.Id = id;
  def.Name = name;
  def.Physics = cutum::BlockPhysicsProfile::Solid();
  def.Physics.Falling = true;
  def.Render.Transparent = false;
  def.Render.Style = cutum::BlockRenderStyle::UCube;
  return def;
}

cutum::BlockDefinition MakeWoodDef(cutum::BlockId id, const std::string &name)
{
  cutum::BlockDefinition def;
  def.Id = id;
  def.Name = name;
  def.Physics = cutum::BlockPhysicsProfile::Solid();
  def.Physics.Flammable = true;
  def.Render.Transparent = false;
  def.Render.Style = cutum::BlockRenderStyle::UCube;
  return def;
}

cutum::BlockDefinition MakeCutoutDef(cutum::BlockId id, const std::string &name,
                                     std::optional<bool> explicitPermeable)
{
  cutum::BlockDefinition def;
  def.Id = id;
  def.Name = name;
  def.Physics = cutum::BlockPhysicsProfile::Solid();
  def.Physics.Movement.Occupancy = 0.0f;
  def.Physics.FluidPermeable = explicitPermeable;
  def.Render.Transparent = false;
  def.Render.Style = cutum::BlockRenderStyle::Cutout;
  return def;
}

std::shared_ptr<cutum::UBlockDefinitionStorage> BuildSampleStorage()
{
  auto storage = std::make_shared<cutum::UBlockDefinitionStorage>();
  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> byId;
  std::unordered_map<std::string, cutum::BlockId> names;

  const std::vector<cutum::BlockDefinition> defs = {
      MakeStoneDef(1, "stone"),
      MakeWaterDef(2, "water"),
      MakeLavaDef(3, "lava"),
      MakeTorchDef(4, "torch"),
      MakeSandDef(5, "sand"),
      MakeWoodDef(6, "wood"),
      MakeCutoutDef(7, "reeds", std::nullopt),
      MakeCutoutDef(8, "sealed_grate", false),
      MakeTorchDef(4100, "runtime_lantern"),
      MakeLavaDef(12000, "overflow_magma"),
  };
  for (const auto &d : defs)
  {
    byId[d.Id] = d;
    names[d.Name] = d.Id;
  }
  storage->ReplaceAll(std::move(byId), std::move(names));
  return storage;
}

void TestDenseTableParityWithCatalogQueries()
{
  auto storage = BuildSampleStorage();
  cutum::UBlockRegistry registry(nullptr, storage);
  const auto catalog = storage->GetCatalogSnapshot();
  Expect(catalog != nullptr && catalog->FastTablesBuilt,
         "published catalog builds fast tables");
  Expect(catalog->HasOverflowIds,
         "overflow id above dense cap sets overflow flag");

  // Build an unindexed manual copy to verify 100% parity between fast path and
  // hash-table fallback across air, defined, unknown, runtime, and overflow IDs.
  cutum::BlockDefinitionCatalog manualCopy(*catalog);
  Expect(!manualCopy.FastTablesBuilt,
         "detached copy does not inherit raw pointers into source catalog");

  const std::vector<cutum::BlockId> probeIds = {
      cutum::BLOCK_AIR, 1, 2, 3, 4, 5, 6, 7, 8, 99, 4095, 4100, 5000, 12000,
      15000};
  for (cutum::BlockId id : probeIds)
  {
    const bool fastTrans = cutum::CatalogIsTransparent(catalog.get(), id);
    const bool slowTrans = cutum::CatalogIsTransparent(&manualCopy, id);
    Expect(fastTrans == slowTrans && registry.IsTransparent(id) == fastTrans,
           "IsTransparent parity");

    const bool fastOpaque = cutum::CatalogIsOpaque(catalog.get(), id);
    Expect(fastOpaque == !fastTrans, "IsOpaque matches !IsTransparent");

    const auto fastStyle = cutum::CatalogGetRenderStyle(catalog.get(), id);
    const auto slowStyle = cutum::CatalogGetRenderStyle(&manualCopy, id);
    Expect(fastStyle == slowStyle && registry.GetRenderStyle(id) == fastStyle,
           "RenderStyle parity");

    const int fastEmit = cutum::CatalogGetLightEmission(catalog.get(), id);
    const int slowEmit = cutum::CatalogGetLightEmission(&manualCopy, id);
    Expect(fastEmit == slowEmit && registry.GetLightEmission(id) == fastEmit,
           "LightEmission parity");

    const bool fastLiq = cutum::CatalogIsLiquid(catalog.get(), id);
    const bool slowLiq = cutum::CatalogIsLiquid(&manualCopy, id);
    Expect(fastLiq == slowLiq && registry.IsLiquid(id) == fastLiq,
           "IsLiquid parity");

    const bool fastMove = cutum::CatalogBlocksMovement(catalog.get(), id);
    const bool slowMove = cutum::CatalogBlocksMovement(&manualCopy, id);
    Expect(fastMove == slowMove && registry.BlocksMovement(id) == fastMove &&
               registry.IsSolid(id) == fastMove,
           "BlocksMovement / IsSolid parity (including fail-closed unknown)");

    const bool fastPerm = cutum::CatalogIsFluidPermeable(catalog.get(), id);
    const bool slowPerm = cutum::CatalogIsFluidPermeable(&manualCopy, id);
    Expect(fastPerm == slowPerm && registry.IsFluidPermeable(id) == fastPerm,
           "IsFluidPermeable parity");

    const bool fastFlood = cutum::CatalogIsFloodable(catalog.get(), id);
    const bool slowFlood = cutum::CatalogIsFloodable(&manualCopy, id);
    Expect(fastFlood == slowFlood && registry.IsFloodable(id) == fastFlood,
           "IsFloodable parity");

    const bool fastFall = cutum::CatalogIsFallingBlock(catalog.get(), id);
    const bool slowFall = cutum::CatalogIsFallingBlock(&manualCopy, id);
    Expect(fastFall == slowFall && registry.IsFallingBlock(id) == fastFall,
           "IsFallingBlock parity");

    const bool fastFlam = cutum::CatalogIsFlammable(catalog.get(), id);
    const bool slowFlam = cutum::CatalogIsFlammable(&manualCopy, id);
    Expect(fastFlam == slowFlam && registry.IsFlammable(id) == fastFlam,
           "IsFlammable parity");
  }

  // Verify TryReplaceEmission updates fast table emission atomically.
  const auto pub = storage->TryReplaceEmission(catalog, 4, 9);
  Expect(pub.Status == cutum::BlockEmissionPublicationStatus::Published,
         "TryReplaceEmission publishes");
  Expect(registry.GetLightEmission(4) == 9,
         "registry sees updated fast-table emission");
  Expect(cutum::CatalogGetLightEmission(catalog.get(), 4) == 14,
         "old pinned catalog keeps previous emission");
  Expect(cutum::CatalogGetLightEmission(pub.CurrentCatalog.get(), 4) == 9,
         "new catalog fast table has updated emission");

  cutum::UBlockDefinitionStorage::ReleaseThreadReads();
}

void TestNoTlsAliasingInSingleExpression()
{
  auto storage = BuildSampleStorage();
  cutum::UBlockRegistry registry(nullptr, storage);

  // Physics: stone (solid, viscosity=1) vs lava (liquid, viscosity=2, damage)
  const auto pStone = registry.Physics(1);
  const auto pLava = registry.Physics(3);
  Expect(pStone.Movement.Occupancy == 1.0f && !pStone.IsLiquid &&
             !pStone.Movement.DamageOnContact,
         "first Physics(stone) not overwritten by second Physics(lava)");
  Expect(pLava.Movement.Occupancy == 0.0f && pLava.IsLiquid &&
             pLava.Movement.DamageOnContact,
         "second Physics(lava) retains lava properties");
  const float occupancyDiff = registry.Physics(1).Movement.Occupancy -
                              registry.Physics(3).Movement.Occupancy;
  Expect(std::fabs(occupancyDiff - 1.0f) < 1e-5f,
         "two Physics() calls in one expression do not alias");

  // Animation: water (8 frames, 4 ticks) vs lava (16 frames, 6 ticks)
  const auto aWater = registry.Animation(2);
  const auto aLava = registry.Animation(3);
  Expect(aWater.FrameCount == 8 && aWater.FrametimeTicks == 4,
         "first Animation(water) not overwritten by second Animation(lava)");
  Expect(aLava.FrameCount == 16 && aLava.FrametimeTicks == 6,
         "second Animation(lava) retains lava properties");
  const int frameSum =
      registry.Animation(2).FrameCount + registry.Animation(3).FrameCount;
  Expect(frameSum == 24,
         "two Animation() calls in one expression do not alias");

  // FluidView: water (FogEnd=20) vs lava (FogEnd=7)
  const auto fvWater = registry.GetFluidView(2);
  const auto fvLava = registry.GetFluidView(3);
  Expect(fvWater.has_value() && fvLava.has_value(),
         "both water and lava have fluid view profiles");
  if (fvWater && fvLava)
  {
    Expect(std::fabs(fvWater->FogEnd - 20.0f) < 1e-4f &&
               std::fabs(fvWater->FogColor.b - 0.35f) < 1e-4f,
           "first GetFluidView(water) not overwritten by second GetFluidView(lava)");
    Expect(std::fabs(fvLava->FogEnd - 7.0f) < 1e-4f &&
               std::fabs(fvLava->FogColor.r - 0.45f) < 1e-4f,
           "second GetFluidView(lava) retains lava properties");
  }
  Expect(!registry.GetFluidView(1).has_value(),
         "solid stone returns empty optional FluidView");

  cutum::UBlockDefinitionStorage::ReleaseThreadReads();
}

void TestConcurrentReloadAndQueries()
{
  auto storage = BuildSampleStorage();
  cutum::UBlockRegistry registry(nullptr, storage);

  std::atomic<bool> stop{false};
  std::atomic<int> failures{0};

  auto readerFn = [&](int threadIndex)
  {
    while (!stop.load(std::memory_order_acquire))
    {
      if (!registry.IsSolid(1) || registry.IsLiquid(1))
      {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
      if (!registry.IsLiquid(2) || !registry.IsTransparent(2))
      {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
      if (registry.GetLightEmission(3) != 15)
      {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
      if (registry.GetIdByTypeName("stone") != 1 ||
          registry.GetPackBlockIdByTypeName("water") != 2)
      {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
      const auto p1 = registry.Physics(1);
      const auto p3 = registry.Physics(3);
      if (p1.IsLiquid || !p3.IsLiquid)
      {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
      const auto fv2 = registry.GetFluidView(2);
      const auto fv3 = registry.GetFluidView(3);
      if (!fv2 || !fv3 || fv2->FogEnd <= fv3->FogEnd)
      {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
      if ((threadIndex & 1) == 0)
      {
        const std::string &name = registry.GetTypeNameById(1);
        if (name != "stone")
        {
          failures.fetch_add(1, std::memory_order_relaxed);
        }
      }
      if (!registry.HasRenderableTexture(1))
      {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
    }
    cutum::UBlockDefinitionStorage::ReleaseThreadReads();
    cutum::UBlockRegistry::ReleaseThreadName();
  };

  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i)
  {
    readers.emplace_back(readerFn, i);
  }

  // Writer repeatedly reloads maps, replaces catalog contents, and updates
  // emission concurrently while readers hammer hot getters.
  for (int iter = 0; iter < 80; ++iter)
  {
    registry.Reload();
    auto snap = storage->GetCatalogSnapshot();
    const int nextEmit = (iter % 2 == 0) ? 10 : 14;
    (void)storage->TryReplaceEmission(snap, 4, nextEmit);
    if (iter % 10 == 0)
    {
      auto fresh = BuildSampleStorage();
      registry.SetDefinitions(fresh);
      storage = fresh;
    }
  }

  stop.store(true, std::memory_order_release);
  for (auto &t : readers)
  {
    t.join();
  }

  Expect(failures.load() == 0,
         "zero invariant failures during concurrent Reload/SetDefinitions/Replace");
  cutum::UBlockDefinitionStorage::ReleaseThreadReads();
  cutum::UBlockRegistry::ReleaseThreadName();
}

} // namespace

int main()
{
  TestDenseTableParityWithCatalogQueries();
  TestNoTlsAliasingInSingleExpression();
  TestConcurrentReloadAndQueries();

  if (Expect.failures != 0)
  {
    std::cerr << Expect.failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "BlockRegistryConcurrencyParityTest: PASS\n";
  return 0;
}
