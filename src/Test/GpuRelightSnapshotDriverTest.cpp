#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/DenseSkyRows.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Lighting/PersistedSectionLight.h"
#include "World/Lighting/GpuFullLightingPipeline.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/FlightFrameTiming.h"
#include "Render/GlIncludes.h"
#include "Test/OrdinaryNewObservation.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <cstdlib>

namespace cutum
{
uint64_t UJobStageTrace::GetStreamingFrameEpoch() { return 0; }
std::string LastSyncTransportAudit;
void CubatariumLogInfo(const char *, const std::string &message)
{
  if(message.find("sync_geometry event=apply")==0) LastSyncTransportAudit=message;
}
}

namespace
{
using namespace cutum;
void Require(bool ok, const char *message)
{ if (!ok) throw std::runtime_error(message); }
void Equal(const RelightComputeResult &cpu, const RelightComputeResult &other)
{
  Require(cpu.inputs_complete && other.inputs_complete &&
              cpu.chunks.size()==other.chunks.size() && !cpu.chunks.empty(),
          "both backends return complete exact write set");
  for(size_t n=0;n<cpu.chunks.size();++n)
    Require(cpu.chunks[n].coord==other.chunks[n].coord &&
                cpu.chunks[n].light_packed==other.chunks[n].light_packed &&
                cpu.chunks[n].padded_light->cells==other.chunks[n].padded_light->cells,
            "all interior and padded bytes match CPU geometry solver");
}
bool Malformed(const LightTransportInput &, std::vector<uint8_t> &out,
               GpuLightTransportWork &work, std::string &)
{ out={255}; work.dispatches=1; work.readbacks=1; return true; }
bool Throwing(const LightTransportInput &, std::vector<uint8_t> &out,
              GpuLightTransportWork &, std::string &)
{ out={255}; throw std::runtime_error("injected transport failure"); }
unsigned BudgetCalls=0;
bool BudgetProbe(const LightTransportInput &, std::vector<uint8_t> &,
                 GpuLightTransportWork &, std::string &)
{ ++BudgetCalls; return false; }

struct Fixture
{
  std::shared_ptr<UBlockDefinitionStorage> definitions=std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry{nullptr,definitions};
  UBlockWorld world;
  RelightJobSpec spec;
  BlockDefinition stone,torch,water;
  const std::vector<glm::ivec3> targets{{-1,-3,-1},{0,-3,-1}};
  Fixture()
  {
    stone.Physics=BlockPhysicsProfile::Solid(); stone.Name="stone";
    torch.Render.Style=BlockRenderStyle::Cross; torch.Name="torch";
    water.Physics.IsLiquid=true; water.Physics.FluidKindPreset=FluidKind::Water; water.Name="water";
    world.SetVerticalProfile({-48,47,-17});
    world.SetFluidDefinitions(definitions.get());
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    spec.min_world_y=-48; spec.max_world_y=-33;
    spec.include_known_air_outputs=true;
  }
  void SetPhase(int phase)
  {
    torch.Lighting.Emission=phase==2?6:14;
    definitions->ReplaceAll({{8,stone},{9,water},{50,torch}},{{"stone",8},{"water",9},{"torch",50}});
    for(int x=-32;x<32;++x)
      for(int z=-32;z<16;++z)
      {
        world.SetBlock({x,32,z},phase==0?8:BLOCK_AIR);
        for(int y=-35;y<=-33;++y) world.SetBlock({x,y,z},phase<3?9:BLOCK_AIR);
      }
    world.SetBlock({-1,-40,-8},phase==3?BLOCK_AIR:50);
    world.SetBlock({0,-40,-8},phase==2?8:BLOCK_AIR);
    if(phase==3) world.GetChunkManager().RemoveChunk(targets[1]);
    // Hostile old bytes cannot become a solver input on either backend.
    std::array<uint8_t,CHUNK_VOLUME> poison; poison.fill(0x97);
    for(const auto coord:targets) world.GetChunkManager().ReplaceSectionLightData(coord,poison);
  }
  UChunkRelightSnapshot Capture()
  {
    auto snapshot=UChunkRelightSnapshot::CaptureSections(world,spec,targets);
    snapshot.SetInputCatalog(registry.GetDefinitionsCatalogSnapshot());
    return snapshot;
  }
};
void PipelineOwner(bool expect_gpu)
{
  Fixture f; f.SetPhase(0);
  auto reference=UChunkRelightSnapshot::CaptureSections(f.world,f.spec,{f.targets[0]});
  reference.SetInputCatalog(f.registry.GetDefinitionsCatalogSnapshot());
  const auto cpu=reference.Compute(f.registry);
  const auto before=GpuLightTransportDispatchCount();
  UGpuFullLightingPipeline pipeline;
  pipeline.RelightChunk(f.world,f.registry,f.targets[0],true,true);
  Require(SyncRelightTransport==nullptr,"pipeline executor scope restores caller selection");
  const auto field=f.world.GetChunkManager().GetSectionLightField(f.targets[0]);
  Require(field && field->GetPaddedData() &&
              field->GetPaddedData()->cells==cpu.chunks[0].padded_light->cells &&
              f.world.HasCompleteLightSamplingCalculation(f.targets[0],f.registry.GetDefinitionsCatalogSnapshot()),
          "actual desktop pipeline publishes exact field and certificate");
  Require(GpuLightTransportDispatchCount()-before==(expect_gpu?15u:0u),
          "actual desktop owner dispatch count matches selected execution");
  Require(LastSyncTransportAudit.find(expect_gpu?"transport=gpu":"transport=cpu_fallback")!=std::string::npos,
          "actual sync audit identifies GPU or CPU fallback");
  const auto receipt=CaptureSectionLight(f.world,f.targets[0],f.registry.GetDefinitionsCatalogSnapshot());
  Require(bool(receipt),"actual desktop result exports frozen content certificate");
  const auto decoded=DecodeSectionLight(EncodeSectionLight(*receipt));
  Require(bool(decoded),"desktop result certificate codec accepts all padded bytes");
  Fixture cold; cold.SetPhase(0);
  const auto cold_catalog=cold.registry.GetDefinitionsCatalogSnapshot();
  Require(cold_catalog!=f.registry.GetDefinitionsCatalogSnapshot() &&
              RestoreSectionLight(cold.world,*decoded,cold_catalog)==SectionLightRestoreResult::Restored &&
              cold.world.HasCompleteLightSamplingCalculation(cold.targets[0],cold_catalog) &&
              cold.world.GetChunkManager().GetSectionLightField(cold.targets[0])->GetPaddedData()->cells==
                  field->GetPaddedData()->cells,
          "GPU/CPU fallback certificate restores under fresh compatible identities");
  bool worker_cpu=false;
  {
    ScopedSyncRelightTransport scope(TryGpuTransportLight);
    std::thread worker([&]{worker_cpu=SyncRelightTransport==nullptr;});
    worker.join();
  }
  Require(worker_cpu && SyncRelightTransport==nullptr,"GPU selection cannot leak into worker or caller");
  std::cout<<"desktop_owner="<<(expect_gpu?"gpu":"no_context_cpu_fallback")<<" PASS\n";
}
void Run(Fixture &fixture)
{
  for(int phase=0;phase<4;++phase)
  {
    fixture.SetPhase(phase);
    auto captured=fixture.Capture(), cpu_snapshot=captured;
    const auto cpu=cpu_snapshot.Compute(fixture.registry);
    const auto gpu=captured.Compute(fixture.registry,TryGpuTransportLight);
    Equal(cpu,gpu);
    Require(gpu.transport==RelightComputeResult::Transport::Gpu &&
                gpu.transport_work.dispatches==15 && gpu.transport_work.readbacks==1,
            "snapshot actually executes GPU transport and readback");
    const auto catalog=fixture.registry.GetDefinitionsCatalogSnapshot();
    Require(ValidateRelightInputs(gpu,fixture.world,catalog,true)==RelightInputValidation::Current,
            "GPU result retains full immutable input validation");
    for(const auto &chunk:gpu.chunks) InstallComputedLight(fixture.world,chunk,true,true);
    Require(fixture.world.RecordLightCalculation(gpu,catalog)==gpu.chunks.size() &&
                fixture.world.HasCompleteLightSamplingCalculation(fixture.targets[1],catalog),
            "GPU padded result installs a current calculation certificate");
    if(phase==3)
      Require(!fixture.world.GetChunkManager().HasChunk(fixture.targets[1]),
              "GPU field-only AIR publication allocates no geometry");
    const auto sample=fixture.world.SampleSceneLight({4,-40,-8});
    Require(sample.packed && UnpackSky(*sample.packed)==(phase==0?0:phase<3?12:15),
            "full-height roof and water context reach negative section");
    if(phase==3)
      for(const auto &chunk:gpu.chunks)
        for(const auto packed:chunk.padded_light->cells)
          Require(UnpackBlock(packed)==0,"GPU removal leaves no stale blocklight");
    auto malformed=fixture.Capture();
    const auto fallback=malformed.Compute(fixture.registry,Malformed);
    Equal(cpu,fallback);
    Require(fallback.transport==RelightComputeResult::Transport::CpuFallback &&
                fallback.transport_fallback_reason=="invalid_or_incomplete_gpu_readback",
            "partial GPU readback is discarded before exact CPU fallback");
    auto throws=fixture.Capture();
    const auto exception_fallback=throws.Compute(fixture.registry,Throwing);
    Equal(cpu,exception_fallback);
    Require(exception_fallback.transport==RelightComputeResult::Transport::CpuFallback &&
                exception_fallback.transport_fallback_reason=="gpu_transport_exception",
            "backend exception cannot publish partial output or lose CPU fallback");
    if(phase==1)
      for(bool sky_only:{false,true})
      {
        fixture.spec.include_skylight=sky_only; fixture.spec.include_block_light=!sky_only;
        auto selected=fixture.Capture(), selected_cpu=selected;
        const auto a=selected_cpu.Compute(fixture.registry);
        const auto b=selected.Compute(fixture.registry,TryGpuTransportLight);
        Equal(a,b);
        Require(b.transport==RelightComputeResult::Transport::Gpu,"selected domain uses real GPU");
      }
    fixture.spec.include_skylight=fixture.spec.include_block_light=true;
    std::cout<<"snapshot_phase="<<phase<<" targets="<<gpu.chunks.size()<<" padded_cells="
             <<gpu.chunks.size()*SectionLightVolume::CellCount<<" GPU PASS\n";
  }
  Fixture clipped;
  clipped.SetPhase(1);
  clipped.world.SetVerticalProfile({-45,39,-17});
  auto clipped_gpu=clipped.Capture(), clipped_cpu=clipped_gpu;
  const auto before=ReadRelightTransportTotals();
  const auto edge=clipped_gpu.Compute(clipped.registry,TryGpuTransportLight);
  Equal(clipped_cpu.Compute(clipped.registry),edge);
  Require(edge.transport==RelightComputeResult::Transport::Gpu,
          "partially clipped negative section uses GPU and exact profile boundary");
  Fixture sparse;
  sparse.world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
  sparse.definitions->ReplaceAll({},{});
  auto budget_gpu=UChunkRelightSnapshot::CaptureSections(sparse.world,sparse.spec,
      {{-1000,-3,0},{1000,-3,0}}), budget_cpu=budget_gpu;
  const auto budget=budget_gpu.Compute(sparse.registry,BudgetProbe);
  Equal(budget_cpu.Compute(sparse.registry),budget);
  const auto after=ReadRelightTransportTotals();
  Require(after.cpu==before.cpu+2 && after.gpu==before.gpu+1 &&
          after.cpu_fallback==before.cpu_fallback+1,
          "completed CPU, GPU and fallback snapshots counted separately");
  Require(BudgetCalls==0 && budget.transport==RelightComputeResult::Transport::CpuFallback &&
              budget.transport_fallback_reason=="snapshot_dense_domain_over_budget",
          "sparse over-budget bounding box falls back before allocation/dispatch");
  std::cout<<"snapshot_edges=field_only_air,partial_profile,dense_cap,backend_exception PASS\n";
}

void TestDenseTransport(int width, int height, int depth, bool sky_only, int profile = 0)
{
  LightTransportInput input;
  input.width = width;
  input.height = height;
  input.depth = depth;
  const int count = width * height * depth;
  input.seeds.resize(count);
  input.transmission.resize(count);
  uint32_t random = 21;
  for (int i = 0; i < count; ++i)
  {
    random = 1664525u * random + 1013904223u;
    const auto kind = random >> 28;
    input.transmission[i] = kind < 3 ? 0 : kind < 6 ? 2 : 1;
    const int sky = kind >= 12 ? 15 : 0;
    const int block = !sky_only && (random & 63) == 0 ? 15 : 0;
    input.seeds[i] = static_cast<uint8_t>(sky | (block << 4));
  }
  input.seeds[0] = sky_only ? 15 : 255;
  if (profile == 1)
  {
    for (auto &value : input.seeds)
      value &= 0x37;
  }
  else if (profile == 2)
    std::fill(input.seeds.begin(), input.seeds.end(), 0);
  else if (profile == 3)
  {
    for (int i = 0; i < count; ++i)
    {
      const bool open = (i / width) % height >= height / 2;
      input.seeds[i] = open ? 15 : 0;
      input.transmission[i] = open ? 1 : 0;
    }
  }
  auto current = input.seeds, next = current;
  const auto index = [=](int x, int y, int z) { return x + width * (y + height * z); };
  for (int step = 0; step < 15; ++step)
  {
    next = input.seeds;
    for (int z = 0; z < depth; ++z)
      for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
          const int i = index(x, y, z);
          if (!input.transmission[i])
            continue;
          int sky = next[i] & 15, block = next[i] >> 4;
          const auto visit = [&](int j)
          {
            sky = std::max(sky, (current[j] & 15) - int(input.transmission[i]));
            block = std::max(block, (current[j] >> 4) - 1);
          };
          if (x > 0) visit(index(x - 1, y, z));
          if (x + 1 < width) visit(index(x + 1, y, z));
          if (y > 0) visit(index(x, y - 1, z));
          if (y + 1 < height) visit(index(x, y + 1, z));
          if (z > 0) visit(index(x, y, z - 1));
          if (z + 1 < depth) visit(index(x, y, z + 1));
          next[i] = static_cast<uint8_t>(sky | (block << 4));
        }
    current.swap(next);
  }
  std::vector<double> timings;
  for (int trial = 0; trial < (count > 10000 ? 9 : 1); ++trial)
  {
    GpuLightTransportWork work;
    std::string reason;
    std::vector<uint8_t> result;
    const auto start = std::chrono::steady_clock::now();
    Require(TryGpuTransportLight(input, result, work, reason), "dense driver dispatch");
    timings.push_back(std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count());
    Require(result == current && work.dispatches == 15 && work.readbacks == 1 &&
                work.scratch_bytes == 8u * count, "dense Jacobi parity and scratch");
  }
  std::sort(timings.begin(), timings.end());
#if defined(_M_X64) || defined(__x86_64__)
  std::vector<uint8_t> rows{0x42};
  if (width % 16 == 0 && sky_only)
  {
    std::vector<double> elapsed;
    for (int repeat = 0; repeat < 9; ++repeat)
    {
      rows.clear();
      const auto begin = std::chrono::steady_clock::now();
      Require(TryDenseSkyRows(input, rows), "aligned sky rows accepted");
      elapsed.push_back(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - begin).count());
      Require(rows == current, "sky rows agree with the independent Jacobi reference");
    }
    std::sort(elapsed.begin(), elapsed.end());
    std::cout << "sky_rows cells=" << count << " profile=" << profile
              << " cpu_ms=" << elapsed[4] << " gpu_ms=" << timings[timings.size()/2] << '\n';
  }
  else
    Require(!TryDenseSkyRows(input, rows) && rows == std::vector<uint8_t>{0x42},
            "unaligned and emitting volumes keep the selected transport");
#endif
  std::cout << "dense cells=" << count << " sky_only=" << sky_only << " profile=" << profile
            << " repeats=" << timings.size() << " median_ms=" << timings[timings.size()/2] << '\n';
}

void TestTransportHostScratch()
{
  LightTransportInput input;
  input.width = 64;
  input.height = 32;
  input.depth = 32;
  const size_t cells = size_t(input.width) * input.height * input.depth;
  input.seeds.resize(cells, 0);
  input.transmission.resize(cells, 1);
  input.seeds[0] = 15;
  std::vector<uint8_t> output;
  GpuLightTransportWork work;
  std::string reason;
  size_t peak = 0;
  {
    observation::Scope measure;
    Require(TryGpuTransportLight(input, output, work, reason),
            "host allocation measurement uses actual compute transport");
    peak = observation::Snapshot().peak;
    Require(output.size() == cells && output[0] == 15 && output[1] == 14 &&
                work.scratch_bytes == 8 * cells && work.dispatches == 15 && work.readbacks == 1,
            "bounded host staging preserves exact output and GPU requests");
    // A single 4-byte staging array is used for packed seeds and material.
    // The peak is the 4-byte readback plus the completed byte array.
    Require(peak >= 5 * cells && peak < 6 * cells && observation::Snapshot().live < 2 * cells,
            "upload staging and readback do not overlap");
  }
  std::vector<uint8_t>().swap(output);
  Require(observation::Snapshot().live == 0, "returned byte buffer retires");
  std::cout << "gpu_transport_memory cells=" << cells << " host_peak=" << peak
            << " gpu_buffer_bytes=" << work.scratch_bytes << " after_release=0\n";
}

void TestVerticalLightRange()
{
  Fixture f;
  f.SetPhase(0);
  f.spec.max_world_y = 47;
  std::vector<glm::ivec3> targets;
  for (int y = -3; y <= 2; ++y)
    targets.emplace_back(-1, y, -1);

  const auto check = [&](bool sky, unsigned layers)
  {
    f.spec.include_skylight = sky;
    auto snapshot = UChunkRelightSnapshot::CaptureSections(f.world, f.spec, targets);
    const auto catalog = f.registry.GetDefinitionsCatalogSnapshot();
    snapshot.SetInputCatalog(catalog);
    const auto cpu = snapshot.Compute(f.registry);
    const auto gpu = snapshot.Compute(f.registry, TryGpuTransportLight);
    Equal(cpu, gpu);
    Require(gpu.chunks.size() == targets.size() &&
                ValidateRelightInputs(gpu, f.world, catalog, true) == RelightInputValidation::Current,
            "all write targets and input evidence survive vertical range selection");
    Require(gpu.transport == RelightComputeResult::Transport::Gpu &&
                gpu.transport_work.dispatches == 15 && gpu.transport_work.readbacks == 1,
            "actual GPU transport for vertical range");
    std::cout << "vertical_sky=" << sky << " layers=" << layers
              << " scratch=" << gpu.transport_work.scratch_bytes << std::endl;
    Require(gpu.transport_work.scratch_bytes == 8u * 9 * CHUNK_VOLUME * layers,
            "GPU scratch covers exactly the expected section layers");
#if defined(_M_X64) || defined(__x86_64__)
    {
      const ScopedPhysicsLight physics;
      const auto selected = snapshot.Compute(f.registry, TryGpuTransportLight);
      Equal(cpu, selected);
      const bool emits = std::any_of(cpu.chunks.begin(), cpu.chunks.end(), [](const auto &data)
      {
        return std::any_of(data.light_packed.begin(), data.light_packed.end(),
                           [](uint8_t v) { return UnpackBlock(v) != 0; });
      });
      Require(emits ? selected.transport == RelightComputeResult::Transport::Gpu &&
                          selected.transport_work.dispatches == 15
                    : selected.transport == RelightComputeResult::Transport::Cpu &&
                          selected.transport_work.dispatches == 0 && selected.transport_work.readbacks == 0,
              "only physics without emitters runs on CPU sky rows");
    }
    Require(!ScopedPhysicsLight::Active(), "manual lighting does not inherit physics");
#endif
    const auto fallback = snapshot.Compute(f.registry, Malformed);
    Require(fallback.transport == RelightComputeResult::Transport::CpuFallback,
            "incomplete vertical readback selects CPU");
    Equal(cpu, fallback);
  };

  // Roof at +32, water at -35..-33 and torch at -40. Skylight and
  // emission together span the entire volume. Test the channels separately.
  check(true, 6);
  check(false, 2);
  f.world.SetBlock({-1, -40, -8}, BLOCK_AIR);
  check(true, 2);
  check(false, 6); // no seeds, keep the full dark transport path
  for (int y : {-16, -1, 0, 15})
  {
    f.world.SetBlock({-1, y, -8}, 50);
    check(false, 3);
    f.world.SetBlock({-1, y, -8}, BLOCK_AIR);
  }
  f.world.SetBlock({-1, 47, -8}, 50);
  check(false, 2);
}

// A missing section above the lamp cuts off direct sky only. Compare a
// combined solve against both single-channel solves, including padding.
void TestLampBelowUnknownSky()
{
  Fixture f;
  f.SetPhase(1);
  f.world.SetKnownOpenSkyAbsentQuery([](glm::ivec3 c) { return c.y != 1; });
  auto full = f.Capture();
  const auto both = full.Compute(f.registry, TryGpuTransportLight);
  f.spec.include_block_light = false;
  const auto sky = f.Capture().Compute(f.registry);
  f.spec.include_skylight = false;
  f.spec.include_block_light = true;
  const auto block = f.Capture().Compute(f.registry);
  Require(!both.inputs_complete && both.unknown_input_chunks &&
              both.transport == RelightComputeResult::Transport::Gpu &&
              both.chunks.size() == 2 && sky.chunks.size() == 2 && block.chunks.size() == 2,
          "unknown sky does not certify the lamp result");
  bool emitted = false;
  for (size_t i = 0; i < both.chunks.size(); ++i)
  {
    const auto &actual = both.chunks[i].padded_light->cells;
    const auto &sun = sky.chunks[i].padded_light->cells;
    const auto &lamp = block.chunks[i].padded_light->cells;
    for (size_t j = 0; j < actual.size(); ++j)
    {
      Require(sun[j] == 0 && actual[j] == lamp[j], "unknown sky preserves only lamp light");
      emitted |= UnpackBlock(lamp[j]) > 0;
    }
  }
  Require(emitted, "lamp below unknown sky still emits");
}

using Clock = std::chrono::steady_clock;
Clock::time_point solve_start, dispatch_entry;
bool TimeTransport(const LightTransportInput &input, std::vector<uint8_t> &out,
                   GpuLightTransportWork &work, std::string &reason)
{
  dispatch_entry = Clock::now();
  return TryGpuTransportLight(input, out, work, reason);
}


std::vector<glm::ivec3> DenseTargets(Fixture &f)
{
  f.spec.max_world_y = 47;
  std::vector<glm::ivec3> targets;
  for (int z = -1; z <= 1; ++z)
    for (int y = -2; y <= 1; ++y)
      for (int x = -1; x <= 1; ++x)
      {
        targets.emplace_back(x, y, z);
        f.world.SetBlock({16*x, 16*y, 16*z}, 8);
        f.world.SetBlock({16*x+15, 16*y+15, 16*z+15}, 9);
      }
  return targets;
}


void TestInstalledChannels(Fixture &f, const RelightComputeResult &computed)
{
  const auto catalog = f.registry.GetDefinitionsCatalogSnapshot();
  for (const auto &data : computed.chunks)
    InstallComputedLight(f.world, data, true, true);
  auto partial = computed;
  // A single changed nibble must invalidate only the corresponding
  // channel. Check both ends of the interior and padded arrays.
  for (size_t i = 0; i < 2; ++i)
  {
    auto &data = partial.chunks[i];
    data.light_packed[i ? 0 : CHUNK_VOLUME - 1] ^= i ? 0x10 : 0x01;
    auto &border = partial.chunks[i + 2];
    auto volume = std::make_shared<SectionLightVolume>(*border.padded_light);
    volume->cells[i ? 0 : volume->cells.size() - 1] ^= i ? 0x10 : 0x01;
    border.padded_light = volume;
  }
  Require(f.world.RecordLightCalculation(partial, catalog) == partial.chunks.size(),
          "a single matching channel is still recorded");
  for (size_t i = 0; i < 2; ++i)
  {
    const auto interior = partial.chunks[i].coord;
    const auto border = partial.chunks[i + 2].coord;
    Require(f.world.LightCalculationsStillCurrent({interior}, i == 1, i == 0, catalog, true) &&
                !f.world.LightCalculationsStillCurrent({interior}, i == 0, i == 1, catalog),
            "only the matching interior is recorded");
    Require(f.world.HasCompleteLightCalculation(border, catalog) &&
                f.world.LightCalculationsStillCurrent({border}, i == 1, i == 0, catalog, true) &&
                !f.world.LightCalculationsStillCurrent({border}, i == 0, i == 1, catalog, true),
            "a stale border cannot authorize sampling in that channel");
  }
  std::vector<double> times;
  for (int i = 0; i < 31; ++i)
  {
    const auto start = Clock::now();
    const auto n = f.world.RecordLightCalculation(computed, catalog);
    times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    Require(n == computed.chunks.size(), "all installed sections verified");
  }
  for (const auto &data : computed.chunks)
    Require(f.world.HasCompleteLightSamplingCalculation(data.coord, catalog),
            "matching interior and border permit sampling");
  std::sort(times.begin(), times.end());
  std::cout << "light_install targets=" << computed.chunks.size()
            << " repeats=31 median_ms=" << times[15] << '\n';
}


void TestTransmissionRows()
{
  // Exercise all sixteen possible exceptions to a uniform solid row. The
  // liquid ID differs only in the high byte from the surrounding stone.
  Fixture f;
  constexpr BlockId water = 0x108;
  f.definitions->ReplaceAll({{8, f.stone}, {water, f.water}}, {{"stone", 8}, {"water", water}});
  for (int x = 0; x < CHUNK_SIZE; ++x)
  {
    for (int z = 0; z < CHUNK_SIZE; ++z)
      f.world.SetBlock({x, -39, z - CHUNK_SIZE}, x == z ? water : 8);
    f.world.SetBlock({x, -40, -1}, water);
  }
  auto snapshot = f.Capture();
  const auto reference = snapshot.Compute(f.registry);
  const auto result = snapshot.Compute(f.registry, [](
      const LightTransportInput &input, std::vector<uint8_t> &out,
      GpuLightTransportWork &work, std::string &reason)
  {
    unsigned lanes = 0;
    bool full = false;
    for (size_t i = 0; i < input.transmission.size(); i += CHUNK_SIZE)
    {
      const auto *row = input.transmission.data() + i;
      const auto n = std::count(row, row + CHUNK_SIZE, 2);
      if (n == CHUNK_SIZE) full = true;
      if (n == 1 && std::count(row, row + CHUNK_SIZE, 0) == CHUNK_SIZE - 1)
        lanes |= 1u << (std::find(row, row + CHUNK_SIZE, 2) - row);
    }
    return full && lanes == 0xffff && TryGpuTransportLight(input, out, work, reason);
  });
  Require(result.transport == RelightComputeResult::Transport::Gpu,
          "uniform water and every mixed row reach the dense transport intact");
  Equal(reference, result);

  for (int x = 0; x < CHUNK_SIZE; ++x)
    f.world.SetBlock({x, -40, -1}, 0x208);
  auto unknown = f.Capture();
  const auto incomplete = unknown.Compute(f.registry, TryGpuTransportLight);
  Require(!incomplete.inputs_complete && !incomplete.content_certificate,
          "a uniform row of unknown IDs cannot authorize publication");
  std::cout << "transmission_rows uniform_water=1 mixed_lanes=16 unknown=refused PASS\n";
}

void TestUniformSkyRows()
{
  // Exercise signed partial end sections, a read-only sky roof, rows
  // of flowing material, and one nonuniform opening in each solid row.
  Fixture f;
  f.SetPhase(3);
  f.world.SetVerticalProfile({-45, 46, -17});
  f.spec.min_world_y = -45;
  f.spec.max_world_y = 46;
  auto targets = DenseTargets(f);
  for (int z = -16; z < 32; ++z)
    for (int x = -16; x < 32; ++x)
    {
      for (int y = -40; y <= -5; ++y)
        f.world.SetBlock({x, y, z}, z % 4 == 0 && x % 16 == 3 ? BLOCK_AIR : 8);
      for (int y = -4; y <= 5; ++y)
        f.world.SetBlock({x, y, z}, 9);
      if (z % 3 == 0)
        f.world.SetBlock({x, 46, z}, 8);
    }
  for (bool emission : {false, true})
  {
    if (emission)
      for (int x = -16; x < 0; ++x)
        f.world.SetBlock({x, 9, -15}, 50);
    auto snapshot = UChunkRelightSnapshot::CaptureSections(f.world, f.spec, targets);
    snapshot.SetInputCatalog(f.registry.GetDefinitionsCatalogSnapshot());
    const auto reference = snapshot.Compute(f.registry);
    ScopedPhysicsLight scope;
    const auto measured = snapshot.Compute(f.registry, TryGpuTransportLight);
    Equal(reference, measured);
    if (emission)
    {
      Require(measured.transport == RelightComputeResult::Transport::Gpu,
              "emitting row retains full transport");
      continue;
    }
    std::vector<double> times;
    for (int i = 0; i < 21; ++i)
    {
      const auto begin = Clock::now();
      const auto result = snapshot.Compute(f.registry, TryGpuTransportLight);
      times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
      Equal(reference, result);
    }
    std::sort(times.begin(), times.end());
    std::cout << "uniform_rows targets=36 repeats=21 median_ms=" << times[10] << '\n';
  }
  auto lower = UChunkRelightSnapshot::CaptureSections(f.world, f.spec, {{-1, 0, -1}});
  lower.SetInputCatalog(f.registry.GetDefinitionsCatalogSnapshot());
  const auto reference = lower.Compute(f.registry);
  ScopedPhysicsLight scope;
  Equal(reference, lower.Compute(f.registry, TryGpuTransportLight));
}

void TestSectionCertificates()
{
  // Exercise an odd number of write targets and sparse geometry with
  // signed coordinates. The final group has no partner for one output.
  Fixture f;
  f.SetPhase(3);
  auto targets = DenseTargets(f);
  targets.pop_back();
  f.world.SetBlock({-32, -40, -32}, 8);
  const auto check = [&](const RelightComputeResult &result)
  {
    const auto &certificate = result.content_certificate;
    Require(certificate && result.inputs_complete && result.chunks.size() == targets.size() &&
                certificate->Inputs().size() == result.read_set.size(),
            "complete input and output certificate");
    for (size_t i = 0; i < result.read_set.size(); ++i)
    {
      const auto coord = result.read_set[i].coord;
      const auto *chunk = f.world.GetChunkManager().GetChunk(coord);
      const auto &input = certificate->Inputs()[i];
      Require(input.coord == coord &&
                  input.content == SectionGeometryContentHash(chunk ? &chunk->GetData() : nullptr),
              "section geometry matches individual reference in read order");
    }
    for (const auto &data : result.chunks)
      for (int domain = 0; domain < 2; ++domain)
        Require(certificate->MatchesOutput(data.coord, *data.padded_light, domain),
                "padded light matches the individual domain reference");
  };
  auto snapshot = UChunkRelightSnapshot::CaptureSections(f.world, f.spec, targets);
  snapshot.SetInputCatalog(f.registry.GetDefinitionsCatalogSnapshot());
  flight_timing::Scope profile(true);
  const auto cpu = snapshot.Compute(f.registry);
  check(cpu);
  const auto cold = profile.phases;
  Require(cold.certificate_sections >= targets.size() && cold.certificate_hash_hits == 0,
          "first certificate hashes the resident sections of this fixture");
  profile.phases = {};
  std::vector<double> times;
  for (int i = 0; i < 21; ++i)
  {
    ScopedPhysicsLight scope;
    const auto begin = Clock::now();
    const auto result = snapshot.Compute(f.registry, TryGpuTransportLight);
    times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
    Require(result.transport == RelightComputeResult::Transport::Cpu,
            "timed fixture uses sky rows without GPU latency");
    Equal(cpu, result);
    check(result);
  }
  std::sort(times.begin(), times.end());
  std::cout << "section_sums targets=35 repeats=21 median_ms=" << times[10] << '\n';
  const auto warm = profile.phases;
  Require(warm.certificate_sections == times.size() * cold.certificate_sections &&
              warm.certificate_hash_hits == warm.certificate_sections,
          "repeated certificates reuse every resident geometry hash");
  std::cout << "certificate_inputs sections=" << cold.certificate_sections
            << " cold_ms=" << cold.certificate_inputs_ms
            << " warm_avg_ms=" << warm.certificate_inputs_ms / times.size()
            << " warm_hits=" << warm.certificate_hash_hits << '\n';
  profile.phases = {};
  f.world.SetBlock({-15, 1, 1}, 50);
  auto lit = UChunkRelightSnapshot::CaptureSections(f.world, f.spec, targets);
  lit.SetInputCatalog(f.registry.GetDefinitionsCatalogSnapshot());
  auto emitted = lit.Compute(f.registry, TryGpuTransportLight);
  check(emitted);
  Require(profile.phases.certificate_sections == cold.certificate_sections &&
              profile.phases.certificate_hash_hits + 1 == cold.certificate_sections,
          "editing one resident section invalidates exactly one geometry hash");
  // A worker can finish an older capture after the resident section was
  // edited. Its content must still refer to the captured block ID array.
  const auto replay = snapshot.Compute(f.registry);
  Require(replay.content_certificate && cpu.content_certificate &&
              replay.content_certificate->Inputs().size() == cpu.content_certificate->Inputs().size(),
          "replaying a captured section keeps all dependencies");
  for (size_t i = 0; i < cpu.content_certificate->Inputs().size(); ++i)
    Require(replay.content_certificate->Inputs()[i].content ==
                cpu.content_certificate->Inputs()[i].content,
            "older snapshot uses its own revision");
  check(lit.Compute(f.registry));
  TestInstalledChannels(f, emitted);
  Require(emitted.transport == RelightComputeResult::Transport::Gpu,
          "check both channels with actual GPU light");
}

void TestDenseSnapshotRows()
{
  Fixture f;
  f.SetPhase(1);
  auto targets = DenseTargets(f);
  auto snapshot = UChunkRelightSnapshot::CaptureSections(f.world, f.spec, targets);
  snapshot.SetInputCatalog(f.registry.GetDefinitionsCatalogSnapshot());
  const auto cpu = snapshot.Compute(f.registry);
  Require(cpu.chunks.size() == 36, "dense signed target set");
  std::vector<double> timings, preparation;
  for (int trial = 0; trial < 15; ++trial)
  {
    solve_start = Clock::now();
    const auto gpu = snapshot.Compute(f.registry, TimeTransport);
    const auto end = Clock::now();
    timings.push_back(std::chrono::duration<double, std::milli>(end - solve_start).count());
    preparation.push_back(std::chrono::duration<double, std::milli>(
        dispatch_entry - solve_start).count());
    Require(gpu.transport == RelightComputeResult::Transport::Gpu &&
                gpu.transport_work.dispatches == 15 && gpu.transport_work.readbacks == 1 &&
                gpu.transport_work.scratch_bytes == 8u * 150 * CHUNK_VOLUME,
            "dense snapshot uses all 150 tiles and actual GPU");
    Equal(cpu, gpu);
  }
  std::sort(timings.begin(), timings.end());
  std::sort(preparation.begin(), preparation.end());
  std::cout << "dense_snapshot targets=36 repeats=15 median_ms=" << timings[7]
            << " preparation_ms=" << preparation[7] << '\n';
}

void TestSnapshotHostScratch()
{
  Fixture fixture;
  fixture.SetPhase(0);
  auto snapshot = fixture.Capture();
  const auto capture = snapshot.InspectBackingStorage();
  const auto layout = UChunkRelightSnapshot::GetComputeStorageLayout();
  size_t cells = 0;
  size_t peak = 0;
  size_t output = 0;
  {
    observation::Scope measure;
    const auto gpu = snapshot.Compute(fixture.registry, TryGpuTransportLight);
    const auto measured = observation::Snapshot();
    StlSourceStorage storage;
    gpu.AddOutputStorage(storage);
    cells = gpu.transport_work.scratch_bytes / 8;
    peak = measured.peak;
    output = measured.live;
    Require(gpu.transport == RelightComputeResult::Transport::Gpu && cells &&
                gpu.inputs_complete && gpu.chunks.size() == fixture.targets.size(),
            "measured snapshot consumes actual GPU staging and returns current light");
    const size_t host_upper = layout.materials + 10 * cells + 8192 +
                              6 * NameStorageAlignmentSlack(std::max<size_t>(cells, 4096));
    Require(capture.supported && storage.bytes.supported &&
                output == storage.bytes.requested && peak <= host_upper,
            "actual GPU snapshot stays inside the simultaneous host requests");
  }
  Require(observation::Snapshot().live == 0, "whole GPU result retires");
  std::cout << "gpu_snapshot_compute_memory cells=" << cells << " capture=" << capture.requested
            << " compute_peak=" << peak << " result=" << output << " retired=0\n";
}
}
int main(int argc,char **argv)
{
  _putenv_s("CUBATARIUM_RELIGHT_AUDIT","1");
  const bool gl33=argc==2 && std::string(argv[1])=="--gl33";
  Fixture fixture; fixture.SetPhase(0);
  auto initial=fixture.Capture(), cpu_snapshot=initial;
  const auto cpu=cpu_snapshot.Compute(fixture.registry);
  const auto no_context=initial.Compute(fixture.registry,TryGpuTransportLight);
  try
  {
    Equal(cpu,no_context);
    Require(no_context.transport==RelightComputeResult::Transport::CpuFallback &&
                no_context.transport_work.dispatches==0 && no_context.transport_work.readbacks==0,
            "missing GL context runs exact CPU fallback without GPU success");
    PipelineOwner(false);
  }
  catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
  if(!glfwInit()) return 77;
  glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE); glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,gl33?3:4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3); glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);
  auto *window=glfwCreateWindow(32,32,"GPU snapshot",nullptr,nullptr);
  if(!window) { glfwTerminate(); return 77; }
  glfwMakeContextCurrent(window); glewExperimental=GL_TRUE;
  if(glewInit()!=GLEW_OK) { glfwDestroyWindow(window); glfwTerminate(); return 77; }
  while(glGetError()!=GL_NO_ERROR) {}
  std::cout<<"GPU: "<<glGetString(GL_RENDERER)<<" GL: "<<glGetString(GL_VERSION)<<'\n';
  int result=0;
  try { Run(fixture); PipelineOwner(true); TestTransmissionRows();
    TestTransportHostScratch(); TestSnapshotHostScratch();
    TestVerticalLightRange(); TestLampBelowUnknownSky(); TestDenseSnapshotRows(); TestSectionCertificates(); TestUniformSkyRows();
    for (bool sky_only : {false, true})
    {
      TestDenseTransport(1, 1, 17, sky_only);
      TestDenseTransport(19, 9, 23, sky_only);
      TestDenseTransport(80, 128, 80, sky_only);
    }
    TestDenseTransport(16, 1, 1, true);
    TestDenseTransport(16, 17, 1, true);
    TestDenseTransport(32, 1, 17, true);
    TestDenseTransport(48, 23, 19, true);
    TestDenseTransport(32, 7, 5, true, 2);
    TestDenseTransport(19, 9, 23, false, 1);
    TestDenseTransport(19, 9, 23, false, 2);
    TestDenseTransport(80, 128, 80, true, 3);
    Require(glGetError()==GL_NO_ERROR,"snapshot driver GL state clean"); }
  catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; result=1; }
  glfwDestroyWindow(window); glfwTerminate(); return result;
}
