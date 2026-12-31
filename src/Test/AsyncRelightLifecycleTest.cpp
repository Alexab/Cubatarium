#include "World/Lighting/AsyncRelightBuilder.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Test/OrdinaryNewObservation.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Lighting/RelightRetryQueue.h"
#include "Core/Jobs/PipelineAdmission.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <future>
#include <iostream>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <string_view>
#include <thread>

namespace cutum
{
std::promise<void> *RunningEntered = nullptr;
std::shared_future<void> RunningRelease;
std::atomic<bool> RunningHookClaimed{false};
struct PublicationStorageSamples
{
  size_t computed{}, before_publish{};
  size_t computed_count{}, publish_count{};
};
PublicationStorageSamples *PublicationStorage = nullptr;
std::string *WorkingStorageReceipt = nullptr;
std::optional<observation::Scope> *OverflowRefusal = nullptr;
// The seam controls scheduling only; cancellation and debt delivery are real.
struct AsyncRelightLifecycleTestAccess
{
  static bool SubmitRetry(UAsyncRelightBuilder &builder, const UBlockWorld &world,
                          const RelightJobSpec &request, uint64_t id, const UBlockRegistry &registry,
                          RelightRetryTiming::Clock::time_point deadline)
  {
    return builder.SubmitWorldDeferredJob(world, request, id, registry, {}, deadline);
  }
  static void FillPendingSlot(UAsyncRelightBuilder &builder)
  {
    builder.Pool.SetMaxPendingJobCount(1);
    builder.Pool.Enqueue([]{});
  }
  static void BlockWorker(UAsyncRelightBuilder &builder,
                          std::promise<void> &entered,
                          std::shared_future<void> release)
  {
    builder.Pool.Enqueue([&entered, release] {
      entered.set_value();
      release.wait();
    });
  }
};
void CubatariumLogInfo(const char *tag, const std::string &message)
{
  if (WorkingStorageReceipt && std::string_view(tag) == "RelightWorkingStorage")
    *WorkingStorageReceipt = message;
  if (OverflowRefusal && std::string_view(tag) == "AsyncRelightStorage" &&
      message.compare(0, sizeof("job=9502 epoch=") - 1, "job=9502 epoch=") == 0)
  {
    std::set_terminate([] {
      std::fputs("relight_worker_overflow unexpected termination during allocation refusal\n", stderr);
      std::_Exit(17);
    });
    OverflowRefusal->emplace(0);
  }
  if (PublicationStorage && std::string_view(tag) == "AsyncRelightStorage")
  {
    if (message == "computed")
    {
      PublicationStorage->computed = observation::Snapshot().live;
      ++PublicationStorage->computed_count;
    }
    else if (message == "before publish")
    {
      PublicationStorage->before_publish = observation::Snapshot().live;
      ++PublicationStorage->publish_count;
    }
  }
  if (RunningEntered && message == "worker_start job=9106" &&
      !RunningHookClaimed.exchange(true))
  {
    RunningEntered->set_value();
    RunningRelease.wait();
  }
}
}

namespace
{
bool SameRequest(const cutum::RelightJobSpec &a,
                 const cutum::RelightJobSpec &b)
{
  return a.job_id == b.job_id && a.block_positions == b.block_positions &&
         a.min_world_y == b.min_world_y && a.max_world_y == b.max_world_y &&
         a.include_block_light == b.include_block_light &&
         a.include_skylight == b.include_skylight &&
         a.frontier_iterations == b.frontier_iterations &&
         a.finalize_pending_gate == b.finalize_pending_gate &&
         a.visible_draw_gate_repair == b.visible_draw_gate_repair &&
         a.column_center_only == b.column_center_only &&
         a.include_known_air_outputs == b.include_known_air_outputs &&
         a.follows_terrain_column_lifetime == b.follows_terrain_column_lifetime &&
         a.known_air_output_sections == b.known_air_output_sections &&
         a.light_sample_output_sections == b.light_sample_output_sections;
}

bool TestCaptureDomain()
{
  using namespace cutum;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  const auto request = [](size_t bytes) { return bytes + NameStorageAlignmentSlack(bytes); };
  using Coord = glm::ivec3;
  using CoordNode = std::_List_node<Coord, void *>;
  using BottomNode = std::_List_node<std::pair<const Coord, int>, void *>;
  using GeometryNode = std::_List_node<std::pair<const Coord, std::array<BlockId, CHUNK_VOLUME>>, void *>;
  using LightNode = std::_List_node<std::pair<const Coord, std::array<uint8_t, CHUNK_VOLUME>>, void *>;
  std::cout << "relight_capture_layout supported=" << StlSourceStorage::SupportedProfile()
            << " coord=" << sizeof(Coord) << " stamp=" << sizeof(ChunkInputStamp)
            << " bucket=" << 2 * sizeof(void *) << " coord_node=" << request(sizeof(CoordNode))
            << " bottom_node=" << request(sizeof(BottomNode)) << " geometry_node=" << request(sizeof(GeometryNode))
            << " light_node=" << request(sizeof(LightNode)) << " large_threshold=" << std::_Big_allocation_threshold
            << " large_slack=" << NameStorageAlignmentSlack(std::_Big_allocation_threshold) << '\n';
#endif
  UBlockWorld world;
  world.SetVerticalProfile({-64, 319, 63});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Physics = BlockPhysicsProfile::Solid();
  definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
  UBlockRegistry registry(nullptr, definitions);

  const glm::ivec3 anchor(-2, 0, -3);
  const glm::ivec3 air(anchor.x, -4, anchor.z);
  for (int x = anchor.x - 3; x <= anchor.x + 2; ++x)
    for (int y = -4; y <= 19; ++y)
      for (int z = anchor.z - 3; z <= anchor.z + 2; ++z)
        if (const glm::ivec3 coord(x, y, z); coord != air)
          world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(3), 8);

  using Domain = UChunkRelightSnapshot::CaptureDomain;
  const auto measure = [&](const char *name, const RelightJobSpec &spec,
                           Domain expected,
                           const std::vector<glm::ivec3> *explicit_sections = nullptr,
                           bool verify_sparse_result = false) {
    observation::Counts captured;
    NameStorageEnvelope backing;
    Domain domain{};
    bool same_inputs = true;
    size_t retired_bytes = 0;
    {
      observation::Scope allocation;
      {
        auto snapshot = explicit_sections
            ? UChunkRelightSnapshot::CaptureSections(world, spec, *explicit_sections)
            : UChunkRelightSnapshot::Capture(world, spec);
        captured = observation::Snapshot();
        backing = snapshot.InspectBackingStorage();
        domain = snapshot.InspectCaptureDomain();
        if (verify_sparse_result)
        {
          const auto result = snapshot.Compute(registry);
          size_t stamp = 0;
          for (const bool sky_only : {false, true})
            for (int x = anchor.x - 1; x <= anchor.x + 1; ++x)
              for (int y = -4; y <= 19; ++y)
              {
                const bool immediate = y <= -1 || y >= 18;
                if (immediate == sky_only)
                  continue;
                for (int z = anchor.z - 1; z <= anchor.z + 1; ++z)
                {
                  same_inputs &= stamp < result.read_set.size() &&
                      result.read_set[stamp].coord == glm::ivec3(x, y, z);
                  ++stamp;
                }
              }
          same_inputs &= stamp == result.read_set.size() && result.chunks.size() == 3 &&
              result.chunks[0].coord == air &&
              result.chunks[1].coord == glm::ivec3(anchor.x, -2, anchor.z) &&
              result.chunks[2].coord == glm::ivec3(anchor.x, 19, anchor.z) &&
              result.chunks[0].padded_light && result.inputs_complete;
        }
      }
      retired_bytes = observation::Snapshot().live;
    }
    const bool exact = domain.targets == expected.targets &&
        domain.immediate_reads == expected.immediate_reads && domain.sky_reads == expected.sky_reads &&
        domain.stamp_capacity == expected.stamp_capacity && backing.supported &&
        backing.requested == captured.live && retired_bytes == 0 && same_inputs;
    std::cout << "relight_capture_domain case=" << name << " exact=" << exact
              << " targets=" << domain.targets << " immediate=" << domain.immediate_reads
              << " sky=" << domain.sky_reads << " capacity=" << domain.stamp_capacity
              << " backing=" << captured.live << " peak=" << captured.peak
              << " allocations=" << captured.attempts << " retired=" << retired_bytes
              << " same_inputs=" << same_inputs << '\n';
    return exact;
  };

  RelightJobSpec column;
  column.block_positions = {anchor * CHUNK_SIZE};
  column.column_center_only = true;
  column.min_world_y = -64;
  column.max_world_y = 319;
  column.known_air_output_sections = {air};
  bool exact = measure("column", column, {24, 216, 0, 216});
  column.min_world_y = -32;
  column.max_world_y = -17;
  column.light_sample_output_sections = {{anchor.x, 19, anchor.z}, {anchor.x, 20, anchor.z}};
  exact &= measure("column-with-holes", column, {3, 54, 162, 216}, nullptr, true);
  column.include_skylight = false;
  exact &= measure("column-block-only", column, {3, 54, 0, 54});

  RelightJobSpec section;
  section.block_positions = {anchor * CHUNK_SIZE + glm::ivec3(0, -48, 0)};
  section.min_world_y = -48;
  section.max_world_y = -33;
  exact &= measure("section", section, {9, 75, 525, 600});

  RelightJobSpec edits;
  edits.min_world_y = -48;
  for (int x = -5; x <= 5; ++x)
    for (int z = -4; z <= 10; ++z)
      for (int y = -48; y <= -43; ++y)
        edits.block_positions.push_back(anchor * CHUNK_SIZE + glm::ivec3(x, y, z));
  exact &= measure("qa-edit-volume", edits, {368, 864, 0, 864});

  const std::vector<glm::ivec3> explicit_sections{
      {anchor.x, -3, anchor.z}, {anchor.x + 12, 0, anchor.z},
      {anchor.x, -3, anchor.z}, {anchor.x, -5, anchor.z}};
  RelightJobSpec explicit_spec;
  explicit_spec.min_world_y = -64;
  exact &= measure("explicit-sections", explicit_spec, {2, 54, 351, 405}, &explicit_sections);
  return exact;
}

struct DenseInputSample
{
  size_t cells{0};
  size_t bytes{0};
};
DenseInputSample DenseInput;

bool ObserveDenseInput(const cutum::LightTransportInput &input,
                       std::vector<uint8_t> &, cutum::GpuLightTransportWork &,
                       std::string &)
{
  DenseInput = {input.seeds.size(), observation::Snapshot().live};
  return false;
}

bool TestComputeStorage(bool fallback)
{
  using namespace cutum;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone, torch;
  stone.Physics = BlockPhysicsProfile::Solid();
  torch.Render.Style = BlockRenderStyle::Cross;
  torch.Lighting.Emission = 14;
  definitions->ReplaceAll({{8, stone}, {50, torch}}, {{"stone", 8}, {"torch", 50}});
  UBlockRegistry registry(nullptr, definitions);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  auto world = std::make_unique<UBlockWorld>();
  world->SetVerticalProfile({-48, 15, -32});
  world->SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (int x = -1; x <= 1; ++x)
    for (int y = -3; y <= 0; ++y)
      for (int z = -1; z <= 1; ++z)
        world->SetBlock(glm::ivec3(x, y, z) * CHUNK_SIZE + glm::ivec3(3), 8);
  world->SetBlock({6, -40, 6}, 50);

  RelightJobSpec spec;
  spec.job_id = 9801;
  spec.block_positions = {{1, -48, 1}, {1, -33, 1}};
  spec.min_world_y = -48;
  spec.max_world_y = 15;
  spec.column_center_only = true;
  auto snapshot = UChunkRelightSnapshot::Capture(*world, spec);
  snapshot.SetInputCatalog(catalog);
  const auto capture = snapshot.InspectBackingStorage();
  const auto domain = snapshot.InspectCaptureDomain();
  const size_t cells = domain.immediate_reads * CHUNK_VOLUME;

  DenseInput = {};
  observation::Counts computed, installed;
  size_t result_bytes = 0, volume_bytes = 0, context_bytes = 0, certificate_bytes = 0;
  size_t after_result = 0, retired = 0, queue_peak = 0;
  bool current = false, settled = true, exact = false;
  {
    observation::Scope measure;
    {
      const auto result = snapshot.Compute(registry, fallback ? ObserveDenseInput : nullptr);
      computed = observation::Snapshot();
      queue_peak = std::max(result.sky_flood_work.peak_queue_requested_bytes,
                            result.block_flood_work.peak_queue_requested_bytes);
      StlSourceStorage output, volumes, context, certificate;
      result.AddOutputStorage(output);
      if (result.content_certificate)
        result.content_certificate->AddStorage(certificate);
      for (const auto &data : result.chunks)
        if (data.padded_light)
          volumes.SharedObject<SectionLightVolume>();
      context.SharedObject<RelightComputeResult>();
      context.VectorBacking(result.read_set);
      result_bytes = output.bytes.requested;
      volume_bytes = volumes.bytes.requested;
      context_bytes = context.bytes.requested;
      certificate_bytes = certificate.bytes.requested;

      current = result.inputs_complete && result.chunks.size() == 4 &&
          SameRequest(result.retry_spec, spec) && result.content_certificate &&
          ValidateRelightInputs(result, *world, catalog, true) == RelightInputValidation::Current &&
          result.transport == (fallback ? RelightComputeResult::Transport::CpuFallback : RelightComputeResult::Transport::Cpu);
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.peak = observation::State.live;
      }
      for (const auto &data : result.chunks)
        settled &= InstallComputedLight(*world, data, true, true);
      settled &= world->RecordLightCalculation(result, catalog) == 4;
      installed = observation::Snapshot();
      const auto shared_context = world->GetRecordedLightInputContext({0, -3, 0}, LightDomain::Sky);
      settled &= shared_context && shared_context->content_certificate == result.content_certificate;
      for (const auto &data : result.chunks)
      {
        settled &= world->GetRecordedLightInputContext(data.coord, LightDomain::Block) == shared_context;
        const auto field = world->GetChunkManager().GetSectionLightField(data.coord);
        settled &= field && field->GetPaddedData() && data.padded_light &&
                   field->GetPaddedData()->cells == data.padded_light->cells;
      }
      exact = output.bytes.supported && computed.live == result_bytes &&
          installed.live == result_bytes + volume_bytes + context_bytes;
    }
    after_result = observation::Snapshot().live;
    world.reset();
    retired = observation::Snapshot().live;
  }

  StlSourceStorage dense_input;
  const auto layout = UChunkRelightSnapshot::GetComputeStorageLayout();
  dense_input.Add(layout.materials);
  dense_input.Buffer(cells, sizeof(uint8_t));
  dense_input.Buffer(cells, sizeof(uint8_t));
  const bool dense_isolated = !fallback ||
      (DenseInput.cells == cells && DenseInput.bytes == dense_input.bytes.requested);
  exact &= capture.supported && current && settled && dense_isolated && queue_peak > 0 &&
      after_result == certificate_bytes + volume_bytes + context_bytes && retired == 0;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  if (!fallback)
  {
    using OutputValue = std::pair<const glm::ivec3, std::array<uint64_t, 2>>;
    using OutputNode = std::_List_node<OutputValue, void *>;
    std::cout << "relight_compute_layout materials=" << layout.materials << " tile=" << layout.tile
              << " column_node=" << layout.column_node << " index_node=" << layout.index_node
              << " chunk_result=" << sizeof(RelightChunkLightData)
              << " padded=" << sizeof(std::_Ref_count_obj2<SectionLightVolume>)
              << " context=" << sizeof(std::_Ref_count_obj2<RelightComputeResult>)
              << " certificate=" << sizeof(RelightContentCertificate) + sizeof(std::_Ref_count<RelightContentCertificate>)
              << " certificate_input=" << sizeof(PersistedSectionLight::Input)
              << " certificate_output_node=" << sizeof(OutputNode) << '\n';
  }
#endif
  std::cout << "relight_compute_storage fallback=" << fallback << " exact=" << exact
            << " current=" << current << " settled=" << settled << " cells=" << cells
            << " capture=" << capture.requested << " compute_peak=" << computed.peak
            << " result=" << result_bytes << " result_observed=" << computed.live
            << " queue_peak=" << queue_peak << " dense_bytes=" << DenseInput.bytes
            << " dense_expected=" << dense_input.bytes.requested
            << " install_peak=" << installed.peak << " install_live=" << installed.live
            << " volumes=" << volume_bytes << " context=" << context_bytes
            << " certificate=" << certificate_bytes << " after_result=" << after_result
            << " retired=" << retired << '\n';
  return exact;
}

struct AirFieldAdmissionObservation
{
  observation::Counts ordinary;
  size_t metadata_attempts{0};
  size_t metadata_peak{0};
  size_t metadata_after{0};
  bool refused{false};
  bool unchanged{false};
  bool installed{false};
  bool retired{false};
};

AirFieldAdmissionObservation TestAirFieldAdmission(int existing, size_t ordinary_limit,
                                                   size_t metadata_limit)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetVerticalProfile({-48, -1, -32});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  auto &manager = world.GetChunkManager();
  const glm::ivec3 coord(-9, -3, 4);
  for (int x = 0; x < existing; ++x)
    manager.EnsureSectionLightField({x, -3, 4});

  RelightChunkLightData data;
  data.coord = coord;
  data.light_packed.fill(0x25);
  auto computed = std::make_shared<SectionLightVolume>();
  computed->cells.fill(0x25);
  data.padded_light = computed;
  const auto input_revision = manager.GetInputRevision();
  const auto geometry_revision = manager.GetGeometryInputRevision();
  const auto metadata = manager.GetMetadataAllocationResource();
  const size_t metadata_before = manager.GetMetadataAllocationSnapshot().live_bytes;
  AirFieldAdmissionObservation out;
  size_t live = metadata_before;
  metadata->SetBeforeAllocationFn([&](size_t bytes) {
    if (out.metadata_attempts++ >= metadata_limit)
      throw std::bad_alloc{};
    live += bytes;
    out.metadata_peak = std::max(out.metadata_peak, live - metadata_before);
  });
  metadata->SetAfterDeallocationFn([&](size_t bytes) { live -= bytes; });
  {
    observation::Scope observe(ordinary_limit);
    try { out.installed = InstallComputedLight(world, data, true, true); }
    catch (const std::bad_alloc &) { out.refused = true; }
    out.ordinary = observation::Snapshot();
  }
  metadata->SetBeforeAllocationFn({});
  metadata->SetAfterDeallocationFn({});
  out.metadata_after = manager.GetMetadataAllocationSnapshot().live_bytes - metadata_before;
  out.unchanged = !manager.GetSectionLightField(coord) &&
      manager.GetSectionLightFieldCount() == static_cast<size_t>(existing) &&
      manager.GetInputRevision() == input_revision &&
      manager.GetGeometryInputRevision() == geometry_revision;
  if (out.refused)
    out.installed = InstallComputedLight(world, data, true, true);
  const auto field = manager.GetSectionLightField(coord);
  out.installed &= field && field->GetPaddedData() && field->GetPaddedData()->cells == computed->cells &&
      field->GetPaddedDomains() == 3 && !manager.HasChunk(coord) &&
      manager.GetGeometryInputRevision() == geometry_revision;
  out.retired = manager.RetireAbsentSectionLightFields(static_cast<size_t>(existing) + 1,
      [&](glm::ivec3 key) { return key != coord; }) == 1 && !manager.GetSectionLightField(coord);
  return out;
}

bool TestAirFieldScanRefusal()
{
  using namespace cutum;
  UChunkManager manager;
  const glm::ivec3 first(0, -3, 4);
  for (int x = 0; x < 8; ++x)
    manager.EnsureSectionLightField({x, -3, 4});
  const auto before = manager.GetInputRevision();
  const auto metadata = manager.GetMetadataAllocationResource();
  size_t attempts = 0;
  metadata->SetBeforeAllocationFn([&](size_t) { ++attempts; throw std::bad_alloc{}; });
  bool refused = false;
  glm::ivec3 visited(-1);
  try
  {
    manager.RetireAbsentSectionLightFields(1, [&](glm::ivec3 key) { visited = key; return true; });
  }
  catch (const std::bad_alloc &) { refused = true; }
  metadata->SetBeforeAllocationFn({});
  const bool unchanged = manager.GetSectionLightFieldCount() == 8 && manager.GetInputRevision() == before;
  glm::ivec3 retried(-1);
  const bool recovered = manager.RetireAbsentSectionLightFields(1, [&](glm::ivec3 key) {
    retried = key;
    return false;
  }) == 1 && !manager.GetSectionLightField(first);
  const bool exact = refused && attempts == 1 && unchanged && recovered && visited == first && retried == first;
  std::cout << "air_light_scan_refusal exact=" << exact << " attempts=" << attempts
            << " first=" << visited.x << " retried=" << retried.x << '\n';

  UChunkManager prefix;
  const glm::ivec3 second(1, -3, 4);
  prefix.EnsureSectionLightField(first);
  prefix.EnsureSectionLightField(second);
  const auto start = prefix.GetInputRevision();
  bool later_refused = false;
  try
  {
    prefix.RetireAbsentSectionLightFields(2, [&](glm::ivec3 key) {
      if (key == second) throw std::bad_alloc{};
      return false;
    });
  }
  catch (const std::bad_alloc &) { later_refused = true; }
  const bool prefix_committed = later_refused && prefix.GetInputRevision() > start &&
      !prefix.GetSectionLightField(first) && prefix.GetSectionLightField(second) &&
      prefix.RetireAbsentSectionLightFields(1, [](glm::ivec3) { return false; }) == 1;
  std::cout << "air_light_scan_committed_prefix exact=" << prefix_committed << '\n';
  return exact && prefix_committed;
}

bool TestAirLightProofTransition()
{
  using namespace cutum;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition torch;
  torch.Render.Style = BlockRenderStyle::Cross;
  torch.Lighting.Emission = 14;
  definitions->ReplaceAll({{50, torch}}, {{"torch", 50}});
  UBlockRegistry registry(nullptr, definitions);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  auto world = std::make_unique<UBlockWorld>();
  world->SetVerticalProfile({-48, -33, -48});
  world->SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  auto &manager = world->GetChunkManager();
  const glm::ivec3 coord(0, -3, 0);
  RelightJobSpec spec;
  spec.block_positions = {{4, -40, 4}};
  spec.min_world_y = -48;
  spec.max_world_y = -33;
  spec.column_center_only = true;
  spec.known_air_output_sections = {coord};
  const auto compute = [&] {
    auto snapshot = UChunkRelightSnapshot::Capture(*world, spec);
    snapshot.SetInputCatalog(catalog);
    return snapshot.Compute(registry);
  };
  auto old_result = compute();
  if (!old_result.inputs_complete || old_result.chunks.size() != 1 ||
      !InstallComputedLight(*world, old_result.chunks.front(), true, true) ||
      world->RecordLightCalculation(old_result, catalog) != 1)
    return false;

  auto field = manager.GetSectionLightField(coord);
  auto old_volume = field->GetPaddedData();
  auto old_context = world->GetRecordedLightInputContext(coord, LightDomain::Block);
  if (!old_volume || !old_context || !old_context->content_certificate ||
      !world->HasCompleteLightSamplingCalculation(coord, catalog))
    return false;
  bool proof_refusals = true;
  for (size_t prefix = 0; prefix < 6; ++prefix)
  {
    bool refused = false;
    observation::Counts counts;
    {
      observation::Scope observe(prefix);
      try { world->RecordLightCalculation(old_result, catalog); }
      catch (const std::bad_alloc &) { refused = true; }
      counts = observation::Snapshot();
    }
    proof_refusals &= refused && counts.live == 0 &&
        world->GetRecordedLightInputContext(coord, LightDomain::Block) == old_context &&
        world->HasCompleteLightSamplingCalculation(coord, catalog);
  }
  old_result = {};

  world->SetBlock({-1, -40, 4}, 50);
  const auto result = compute();
  if (!result.inputs_complete || !result.content_certificate || result.chunks.size() != 1 ||
      !result.chunks.front().padded_light || result.chunks.front().padded_light->cells == old_volume->cells)
    return false;
  const auto revision_before = field->GetRevision();
  const auto input_before = manager.GetInputRevision();
  bool volume_refused = false;
  {
    observation::Scope observe(0);
    try { InstallComputedLight(*world, result.chunks.front(), true, true); }
    catch (const std::bad_alloc &) { volume_refused = true; }
  }
  const bool preserved = volume_refused && field->GetRevision() == revision_before &&
      field->GetPaddedData() == old_volume && manager.GetInputRevision() == input_before &&
      world->GetRecordedLightInputContext(coord, LightDomain::Block) == old_context;

  StlSourceStorage previous, incoming, additional, validation;
  previous.SharedObject<SectionLightField>();
  previous.SharedObject<SectionLightVolume>();
  previous.SharedObject<RelightComputeResult>();
  old_context->AddBackingStorage(previous);
  old_context->content_certificate->AddStorage(previous);
  result.AddOutputStorage(incoming);
  additional.SharedObject<SectionLightVolume>();
  additional.SharedObject<RelightComputeResult>();
  additional.Buffer(result.read_set.size(), sizeof(ChunkInputStamp));
  {
    const UBlockWorld::InputStampValidationBatch validation_batch;
    validation.Hash(validation_batch.air_floors);
  }
  observation::Counts after_install, after_record;
  bool installed = false;
  int recorded = 0;
  {
    observation::Scope observe;
    installed = InstallComputedLight(*world, result.chunks.front(), true, true);
    after_install = observation::Snapshot();
    recorded = world->RecordLightCalculation(result, catalog);
    after_record = observation::Snapshot();
  }
  auto context = world->GetRecordedLightInputContext(coord, LightDomain::Block);
  const bool replaced = installed && recorded == 1 && context && context != old_context &&
      context->content_certificate == result.content_certificate && field->GetPaddedData() != old_volume &&
      world->HasCompleteLightSamplingCalculation(coord, catalog);
  context.reset();
  old_context.reset();
  old_volume.reset();
  field.reset();
  world.reset();
  const auto retired = observation::Snapshot().live;
  const bool exact = previous.bytes.supported && proof_refusals && preserved && replaced &&
      after_install.attempts == 1 && after_record.attempts == 7 &&
      after_record.live == additional.bytes.requested &&
      after_record.peak == additional.bytes.requested + validation.bytes.requested && retired == 0;
  std::cout << "air_light_proof_transition exact=" << exact << " proof_refusals=" << proof_refusals
            << " volume_refusal=" << preserved << " replaced=" << replaced
            << " previous=" << previous.bytes.requested << " incoming=" << incoming.bytes.requested
            << " install_live=" << after_install.live << " extra_peak=" << after_record.peak
            << " retained=" << after_record.live << " validation_scratch=" << validation.bytes.requested
            << " attempts=" << after_record.attempts
            << " overlap=" << previous.bytes.requested + incoming.bytes.requested + after_record.peak
            << " retired=" << retired << '\n';
  return exact;
}

bool TestAirFieldInstall()
{
  bool exact = true;
  for (int existing : {0, 8})
  {
    const auto success = TestAirFieldAdmission(existing, SIZE_MAX, SIZE_MAX);
    std::cout << "air_light_install existing=" << existing << " installed=" << success.installed
              << " retired=" << success.retired << " ordinary_requests=" << success.ordinary.attempts
              << " ordinary_peak=" << success.ordinary.peak << " ordinary_retained=" << success.ordinary.live
              << " metadata_requests=" << success.metadata_attempts << " metadata_peak=" << success.metadata_peak
              << " metadata_retained=" << success.metadata_after << '\n';
    exact &= success.installed && success.retired && success.ordinary.attempts >= 2 && success.metadata_attempts > 0;
    for (bool ordinary : {true, false})
    {
      const auto attempts = ordinary ? success.ordinary.attempts : success.metadata_attempts;
      for (size_t prefix = 0; prefix < attempts; ++prefix)
      {
        const auto row = TestAirFieldAdmission(existing, ordinary ? prefix : SIZE_MAX,
                                               ordinary ? SIZE_MAX : prefix);
        const bool recovered = row.refused && row.unchanged && row.installed && row.retired;
        exact &= recovered;
        std::cout << "air_light_install_refusal existing=" << existing << " ordinary=" << ordinary
                  << " prefix=" << prefix << " refused=" << row.refused << " unchanged=" << row.unchanged
                  << " installed=" << row.installed << " retired=" << row.retired
                  << " retained_metadata=" << row.metadata_after << '\n';
      }
    }
  }
  const bool scan = TestAirFieldScanRefusal();
  const bool transition = TestAirLightProofTransition();
  return scan && transition && exact;
}

bool TestPublicationStorage(bool precaptured)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Physics = BlockPhysicsProfile::Solid();
  definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetVerticalProfile({-48, 15, -32});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (int x = -1; x <= 1; ++x)
    for (int y = -3; y <= 0; ++y)
      for (int z = -1; z <= 1; ++z)
        world.SetBlock({x * CHUNK_SIZE + 3, y * CHUNK_SIZE + 3, z * CHUNK_SIZE + 3}, 8);
  RelightJobSpec spec;
  spec.job_id = precaptured ? 9301 : 9302;
  spec.block_positions = {{4, -40, 4}};
  spec.min_world_y = -48;
  spec.max_world_y = 15;
  spec.column_center_only = true;
  const auto model = UChunkRelightSnapshot::Capture(world, spec).InspectBackingStorage();
  auto owner = std::make_unique<UAsyncRelightBuilder>(1);
  auto &builder = *owner;
  PublicationStorageSamples storage;
  size_t completed_bytes = 0, returned_bytes = 0, drain_attempts = 0;
  bool ready = false, first_refused = false, preserved = false, second_refused = false;
  bool returned_current = false;
  {
    observation::Scope measure;
    {
      PublicationStorage = &storage;
      if (precaptured)
        builder.Enqueue(UChunkRelightSnapshot::Capture(world, spec), registry);
      else
        builder.EnqueueJob(world, spec, registry);
      builder.WaitIdle();
      PublicationStorage = nullptr;
      ready = builder.GetCompletedSize() == 1 && builder.HasInFlightJob(spec.job_id);
      completed_bytes = observation::Snapshot().live;
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.fail_after = observation::State.attempts;
      }
      try { (void)builder.DrainCompleted(1); }
      catch (const std::bad_alloc &) { first_refused = true; }
      preserved = builder.GetCompletedSize() == 1 && builder.HasInFlightJob(spec.job_id);
      const auto attempts_before = observation::Snapshot().attempts;
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.fail_after = attempts_before + 1;
      }
      std::vector<RelightComputeResult> result;
      try { result = builder.DrainCompleted(1); }
      catch (const std::bad_alloc &) { second_refused = true; }
      drain_attempts = observation::Snapshot().attempts - attempts_before;
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.fail_after = SIZE_MAX;
      }
      returned_bytes = observation::Snapshot().live;
      returned_current = result.size() == 1 && SameRequest(result.front().retry_spec, spec) &&
          result.front().work_token.generation == spec.job_id &&
          result.front().submitEpoch == builder.SubmitEpoch() &&
          result.front().content_certificate && result.front().chunks.size() == 4 &&
          ValidateRelightInputs(result.front(), world, registry.GetDefinitionsCatalogSnapshot(), true) ==
              RelightInputValidation::Current &&
          !builder.HasPendingWork() && !builder.HasInFlightJob(spec.job_id);
      builder.CancelPending();
    }
    owner.reset();
  }
  const size_t released = storage.computed - storage.before_publish;
  const auto final = observation::Snapshot().live;
  std::cout << "async_relight_storage path=" << (precaptured ? "precaptured" : "world")
            << " model=" << model.requested << " computed=" << storage.computed
            << " before_publish=" << storage.before_publish << " released=" << released
            << " completed=" << completed_bytes << " returned=" << returned_bytes
            << " first_preserved=" << (first_refused && preserved)
            << " drain_attempts=" << drain_attempts << " second_refused=" << second_refused
            << " returned_current=" << returned_current << " final_live=" << final << '\n';
  return model.supported && ready && storage.computed_count == 1 && storage.publish_count == 1 &&
         released == model.requested && model.requested > 0 && first_refused && preserved &&
         drain_attempts == 1 && !second_refused && returned_current && final == 0;
}

bool TestWrappedRelightResize()
{
  using namespace cutum;
  using namespace std::chrono_literals;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetVerticalProfile({-48, -33, -48});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncRelightBuilder builder(1);
  builder.SetCompletedCapacity(3);
  std::array<RelightJobSpec, 4> specs;
  const auto submit = [&](size_t offset) {
    auto &spec = specs[offset];
    spec.job_id = 9401 + offset;
    spec.block_positions = {{4, -40, 4}};
    spec.min_world_y = -48;
    spec.max_world_y = -33;
    spec.column_center_only = true;
    spec.include_known_air_outputs = true;
    spec.known_air_output_sections = {{0, -3, 0}};
    builder.EnqueueJob(world, spec, registry);
    return builder.WaitIdleFor(5s);
  };
  for (size_t i = 0; i < 3; ++i)
    if (!submit(i))
      return false;
  const auto first = builder.DrainCompleted(1);
  if (first.size() != 1 || first.front().job_id != specs[0].job_id || !submit(3))
    return false;
  StlSourceStorage first_before;
  first.front().AddOutputStorage(first_before);

  bool refused = false;
  observation::Counts failed;
  {
    observation::Scope measure(0);
    try { builder.SetCompletedCapacity(1); }
    catch (const std::bad_alloc &) { refused = true; }
    failed = observation::Snapshot();
  }
  const bool preserved = refused && builder.GetCompletedCapacity() == 3 &&
      builder.GetCompletedSize() == 3 && !builder.GetCompletedDiscardedOverflow() &&
      builder.GetOutstandingRequestCount() == 3 &&
      builder.HasInFlightJob(specs[1].job_id) && builder.HasInFlightJob(specs[2].job_id) &&
      builder.HasInFlightJob(specs[3].job_id) && builder.TakeOverflowJobs().empty();
  std::cout << "relight_resize_refusal prefix=0 preserved=" << preserved
            << " live=" << failed.live << '\n';
  if (!preserved || failed.live)
    return false;

  observation::Counts success;
  {
    observation::Scope measure;
    builder.SetCompletedCapacity(1);
    success = observation::Snapshot();
  }
  const auto after_resize = builder.GetOutstandingRequestCount();
  const auto retry = builder.TakeOverflowJobs();
  const auto after_transfer = builder.GetOutstandingRequestCount();
  const auto newest = builder.DrainCompleted(1);
  StlSourceStorage first_after;
  first.front().AddOutputStorage(first_after);
  const bool valid = builder.GetCompletedCapacity() == 1 &&
      after_resize == 3 && after_transfer == 1 && builder.GetOutstandingRequestCount() == 0 &&
      builder.GetCompletedDiscardedOverflow() == 2 && retry.size() == 2 &&
      SameRequest(retry[0], specs[1]) && SameRequest(retry[1], specs[2]) &&
      newest.size() == 1 && newest.front().job_id == specs[3].job_id &&
      first_before.bytes.requested > 0 && first_after.bytes.requested == first_before.bytes.requested &&
      first.front().job_id == specs[0].job_id && SameRequest(first.front().retry_spec, specs[0]) &&
      !builder.HasPendingWork() && builder.TakeOverflowJobs().empty();
  std::cout << "relight_resize_success retry=" << retry.size() << " kept=" << newest.size()
            << " exact=" << valid << " attempts=" << success.attempts
            << " observed_peak=" << success.peak << " returned_bytes=" << first_after.bytes.requested << '\n';
  StlSourceStorage replacement;
  replacement.Buffer(1, sizeof(RelightComputeResult));
  return valid && success.attempts == 1 && success.peak == replacement.bytes.requested;
}

bool TestRelightCompletedCeiling()
{
  using namespace cutum;
  auto &tune = URuntimeTuning::Get();
  const auto old_slots = tune.RelightCompletedSlots;
  tune.RelightCompletedSlots = 129;
  UAsyncRelightBuilder builder(1);
  tune.RelightCompletedSlots = old_slots;
  const auto initial = builder.GetCompletedCapacity();
  builder.SetCompletedCapacity(1);
  builder.SetCompletedCapacity(129);
  const auto resized = builder.GetCompletedCapacity();
  const auto storage = builder.InspectStorage();
  std::cout << "relight_resize_ceiling requested=129 initial=" << initial << " resized=" << resized
            << " slot_bytes=" << storage.completed_slots.requested << '\n';
  return initial == 128 && resized == initial && storage.completed == 0;
}

bool TestRelightOverflowRefusal(bool precaptured, bool bounded)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetVerticalProfile({-48, -33, -48});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncRelightBuilder builder(1);
  builder.SetCompletedCapacity(bounded ? 1 : 0);
  RelightJobSpec first;
  first.job_id = 9501;
  first.block_positions = {{4, -40, 4}};
  first.min_world_y = -48;
  first.max_world_y = -33;
  first.column_center_only = true;
  first.include_known_air_outputs = true;
  first.known_air_output_sections = {{0, -3, 0}};
  auto second = first;
  second.job_id = 9502;
  second.block_positions = {{5, -40, 4}};
  const auto submit = [&](const RelightJobSpec &spec) {
    if (precaptured)
      builder.Enqueue(UChunkRelightSnapshot::Capture(world, spec), registry);
    else
      builder.EnqueueJob(world, spec, registry);
    return builder.WaitIdleFor(5s);
  };
  if (!submit(first) || builder.GetCompletedSize() != 1 || !builder.HasInFlightJob(first.job_id))
    return false;

  std::optional<observation::Scope> refusal;
  OverflowRefusal = &refusal;
  if (!submit(second))
    builder.WaitIdle();
  OverflowRefusal = nullptr;
  const auto publication = observation::Snapshot();
  const bool armed = refusal.has_value();
  refusal.reset();
  const auto &kept_spec = bounded ? second : first;
  const auto &retry_spec = bounded ? first : second;
  const size_t publish_refusals = bounded ? 0 : 1;
  const bool published = armed && publication.attempts == publish_refusals &&
      publication.refusals == publish_refusals && !builder.HasInFlightJob(retry_spec.job_id) &&
      builder.HasInFlightJob(kept_spec.job_id) && builder.GetCompletedSize() == 1 &&
      builder.GetOutstandingRequestCount() == 2 &&
      builder.GetCompletedDiscardedOverflow() == (bounded ? 1u : 0u);
  const auto kept = builder.DrainCompleted(1);
  if (!published || kept.size() != 1 || !SameRequest(kept.front().retry_spec, kept_spec) ||
      !builder.HasPendingWork() || builder.GetInFlightCount() != 0 || builder.GetOutstandingRequestCount() != 1)
    return false;

  observation::Counts transfer;
  bool retry_retained = false;
  {
    observation::Scope fail(0);
    retry_retained = builder.TakeOverflowJobs().empty() && builder.HasPendingWork();
    transfer = observation::Snapshot();
  }
  // World cancellation and re-admission of a reused ID cannot consume the
  // older overflow record before it is delivered to the retry consumer.
  builder.CancelPending();
  const auto cancelled = builder.TakeDiscardedJobs();
  const bool submitted_again = submit(retry_spec);
  RelightRetryQueue deferred;
  observation::Counts handoff;
  {
    observation::Scope fail(0);
    builder.TransferOverflowJobs(deferred);
    handoff = observation::Snapshot();
  }
  const bool one_retry = deferred.Size() == 1 && builder.GetOutstandingRequestCount() == 1;
  bool exact_retry = false;
  deferred.Drain(1, [&](const RelightJobSpec &retry) {
    exact_retry = SameRequest(retry, retry_spec);
    return true;
  });
  const auto successor = builder.DrainCompleted(1);
  const bool exact = submitted_again && cancelled.empty() && one_retry && exact_retry &&
      deferred.Empty() && successor.size() == 1 &&
      SameRequest(successor.front().retry_spec, retry_spec) && successor.front().inputs_complete &&
      ValidateRelightInputs(successor.front(), world,
          registry.GetDefinitionsCatalogSnapshot(), true) == RelightInputValidation::Current &&
      !successor.front().chunks.empty() && !builder.HasPendingWork();
  std::cout << "relight_worker_overflow path=" << (precaptured ? "precaptured" : "world")
            << " bounded=" << bounded << " armed=" << armed
            << " publication_attempts=" << publication.attempts
            << " publication_refusals=" << publication.refusals
            << " transfer_refusals=" << transfer.refusals << " retry_retained=" << retry_retained
            << " handoff_attempts=" << handoff.attempts << " exact=" << exact << '\n';
  return exact && retry_retained && transfer.refusals == 1 && transfer.live == 0 &&
      handoff.attempts == 0;
}

bool TestPipelineStorageCheckpoint()
{
  using namespace cutum;
  using namespace std::chrono_literals;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetVerticalProfile({-48, -33, -48});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncRelightBuilder builder(1);
  builder.SetCompletedCapacity(2);
  RelightJobSpec spec;
  spec.job_id = 9600;
  spec.block_positions = {{4, -40, 4}};
  spec.min_world_y = -48;
  spec.max_world_y = -33;
  spec.column_center_only = true;
  spec.include_known_air_outputs = true;
  spec.known_air_output_sections = {{0, -3, 0}};
  const auto original = spec;
  builder.EnqueueJob(world, spec, registry);
  if (!builder.WaitIdleFor(5s))
    return false;
  spec.job_id = 9601;
  builder.EnqueueJob(world, spec, registry);
  if (!builder.WaitIdleFor(5s))
    return false;
  const auto pair = builder.InspectStorage();
  const auto returned = builder.DrainCompleted(1);
  if (pair.completed != 2 || pair.retries != 2 || returned.size() != 1 ||
      !SameRequest(returned.front().retry_spec, original))
    return false;
  StlSourceStorage payload, vector;
  const auto ready = builder.InspectStorage();
  if (ready.completed != 1 || ready.captures != 0 || ready.retries != 1 ||
      ready.capture_backing.requested != 0 || ready.completed_backing.requested == 0)
    return false;

  auto captured_spec = spec;
  captured_spec.job_id = 9602;
  auto captured = UChunkRelightSnapshot::Capture(world, captured_spec);
  const auto one_capture = captured.InspectBackingStorage();
  spec.job_id = 9603;
  RelightRetryQueue world_retries;
  const auto empty_world = world_retries.InspectStorage();
  std::promise<void> entered, release;
  std::future<void> started = entered.get_future();
  AsyncRelightLifecycleTestAccess::BlockWorker(builder, entered, release.get_future().share());
  if (started.wait_for(5s) != std::future_status::ready)
  {
    release.set_value();
    (void)builder.WaitIdleFor(5s);
    return false;
  }
  builder.Enqueue(std::move(captured), registry);
  builder.EnqueueJob(world, spec, registry);
  UAsyncRelightBuilder::StorageSnapshot simultaneous;
  std::optional<UAsyncRelightBuilder::DispatchStorage> dispatch;
  observation::Counts allocations;
  {
    observation::Scope fail(0);
    returned.front().AddOutputStorage(payload);
    vector.VectorBacking(returned);
    simultaneous = builder.InspectStorage();
    dispatch = builder.InspectDispatchStorage();
    allocations = observation::Snapshot();
  }
  const auto work_slots = UPipelineAdmission::Get().ReadReservations().work_slots;
  builder.CancelPending();
  const auto cancelled = builder.InspectStorage();
  builder.TransferDiscardedJobs(world_retries);
  const auto transferred = builder.InspectStorage();
  const auto deferred = world_retries.InspectStorage();
  release.set_value();
  const bool idle = builder.WaitIdleFor(5s);
  const auto joined_retry_before = cancelled.retry_storage.requested + empty_world.requested;
  const auto drained_dispatch = builder.InspectDispatchStorage();
  if (!dispatch || dispatch->precaptured != 1 || dispatch->world != 1 || dispatch->inputs != 2 ||
      !dispatch->queueBytes || !drained_dispatch || drained_dispatch->inputs ||
      drained_dispatch->active || drained_dispatch->world || drained_dispatch->precaptured)
    return false;
  std::cout << "relight_dispatch precaptured=1 world=1 inputs=2 retired=0 inline="
            << dispatch->inlineSize << " allocations=" << allocations.attempts << '\n';
  const auto joined_retry_after = transferred.retry_storage.requested + deferred.requested;
  if (!idle || world_retries.Size() != 3 || !payload.bytes.requested ||
      pair.completed_backing.requested != ready.completed_backing.requested + payload.bytes.requested)
    return false;
  StlSourceStorage held;
  for (const auto &term : {simultaneous.capture_backing, simultaneous.completed_slots,
                           simultaneous.completed_backing, simultaneous.retry_storage,
                           empty_world, payload.bytes, vector.bytes})
  {
    if (!term.supported || term.overflow)
      return false;
    held.Add(term.requested);
  }
  auto &admission = UPipelineAdmission::Get();
  struct RestoreSlots {
    size_t previous;
    ~RestoreSlots() { UPipelineAdmission::Get().SetWorkSlotCap(previous); }
  } restore{admission.ReadReservations().work_slot_limit};
  const auto retry_count = world_retries.Size();
  const auto submit = [&](const RelightJobSpec &job) {
    return builder.SubmitDeferredJob(world, job, job.job_id, registry);
  };
  admission.SetWorkSlotCap(0);
  world_retries.Drain(3, submit);
  if (world_retries.Size() != retry_count || world_retries.InspectStorage().requested != deferred.requested ||
      admission.WorkSlotsInUse() || builder.HasPendingWork())
    return false;
  admission.SetWorkSlotCap(1);
  unsigned delivered = 0;
  for (size_t i = 0; i < retry_count; ++i)
  {
    world_retries.Drain(1, submit);
    if (!builder.WaitIdleFor(5s))
      return false;
    const auto batch = builder.DrainCompleted(1);
    if (batch.size() != 1 || batch.front().chunks.empty())
      return false;
    auto expected = original;
    expected.job_id = batch.front().job_id;
    if (expected.job_id < 9601 || expected.job_id > 9603 ||
        !SameRequest(batch.front().retry_spec, expected))
      return false;
    delivered |= 1u << (expected.job_id - 9601);
  }
  const auto end = builder.InspectStorage();
  if (!held.bytes.supported || held.bytes.overflow || delivered != 7 || !world_retries.Empty() ||
      end.captures || end.completed || end.retries || builder.HasPendingWork() ||
      admission.WorkSlotsInUse() || !SameRequest(returned.front().retry_spec, original))
    return false;
  std::cout << "relight_held returned=" << payload.bytes.requested
            << " vector=" << vector.bytes.requested << " world=" << empty_world.requested
            << " pair=" << pair.completed_backing.requested << " total=" << held.bytes.requested
            << " blocked=" << retry_count << " resumed_mask=" << delivered
            << " terminal_slots=" << admission.WorkSlotsInUse() << '\n';
  const bool exact = idle && !allocations.attempts && one_capture.supported && one_capture.requested > 0 &&
      simultaneous.capture_backing.supported && simultaneous.completed_slots.supported &&
      simultaneous.completed_backing.supported && simultaneous.retry_storage.supported && deferred.supported &&
      simultaneous.captures == 2 && simultaneous.capture_backing.requested == 2 * one_capture.requested &&
      simultaneous.capture_peak_count == 2 && simultaneous.capture_peak_bytes == simultaneous.capture_backing.requested &&
      simultaneous.completed == 1 && simultaneous.completed_backing.requested == ready.completed_backing.requested &&
      simultaneous.retries == 3 && work_slots == 2 && cancelled.captures == 0 &&
      cancelled.capture_backing.requested == 0 && cancelled.completed == 0 && cancelled.retries == 3 &&
      transferred.retries == 0 && retry_count == 3 && joined_retry_before == joined_retry_after &&
      UPipelineAdmission::Get().ReadReservations().work_slots == 0;
  std::cout << "relight_pipeline_storage exact=" << exact << " observations=" << allocations.attempts
            << " captures=" << simultaneous.captures << " capture_bytes=" << simultaneous.capture_backing.requested
            << " capture_peak=" << simultaneous.capture_peak_bytes << " completed=" << simultaneous.completed
            << " completed_slots=" << simultaneous.completed_slots.requested
            << " completed_bytes=" << simultaneous.completed_backing.requested << " retries=" << simultaneous.retries
            << " retry_bytes=" << simultaneous.retry_storage.requested << " cancelled_capture=" << cancelled.capture_backing.requested
            << " retry_join_before=" << joined_retry_before << " retry_join_after=" << joined_retry_after
            << " work_slots=" << work_slots << '\n';
  return exact;
}

bool TestWorkingStorageHandoff()
{
  using namespace cutum;
  using namespace std::chrono_literals;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetVerticalProfile({-48, -33, -48});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });

  UAsyncRelightBuilder builder(1);
  builder.SetCompletedCapacity(2);
  RelightJobSpec spec;
  spec.job_id = 9701;
  spec.block_positions = {{4, -40, 4}};
  spec.min_world_y = -48;
  spec.max_world_y = -33;
  spec.column_center_only = true;
  spec.include_known_air_outputs = true;
  spec.known_air_output_sections = {{0, -3, 0}};
  builder.EnqueueJob(world, spec, registry);
  if (!builder.WaitIdleFor(5s))
    return false;
  const auto ready = builder.InspectStorage();
  if (ready.completed != 1 || ready.captures != 0 || !ready.completed_backing.requested)
    return false;

  spec.job_id = 9702;
  spec.block_positions = {{20, -40, 4}};
  spec.known_air_output_sections = {{1, -3, 0}};
  auto captured = UChunkRelightSnapshot::Capture(world, spec);
  const auto capture_model = captured.InspectBackingStorage();
  std::string record;
  WorkingStorageReceipt = &record;
  builder.Enqueue(std::move(captured), registry);
  builder.WaitIdle();
  WorkingStorageReceipt = nullptr;
  if (record.empty())
    return false;
  const auto overlap = nlohmann::json::parse(record);
  const auto after = builder.InspectStorage();
  const auto results = builder.DrainCompleted(2);
  if (results.size() != 2 || results.front().job_id != 9701 || results.back().job_id != 9702)
    return false;

  StlSourceStorage output;
  results.back().AddOutputStorage(output);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto retired = builder.InspectStorage();
  const bool exact =
      capture_model.supported && capture_model.requested && output.bytes.supported && output.bytes.requested &&
      overlap["job_id"] == 9702 && overlap["epoch"] == builder.SubmitEpoch() &&
      overlap["captures"] == 1 && overlap["capture_requested_bytes"] == capture_model.requested &&
      overlap["own_capture_requested_bytes"] == capture_model.requested &&
      overlap["working_output_requested_bytes"] == output.bytes.requested &&
      overlap["ready_count"] == 1 && overlap["ready_backing_requested_bytes"] == ready.completed_backing.requested &&
      overlap["ready_slot_requested_bytes"] == ready.completed_slots.requested &&
      overlap["combined_requested_bytes"] == capture_model.requested + output.bytes.requested +
          ready.completed_backing.requested + ready.completed_slots.requested &&
      after.captures == 0 && after.capture_backing.requested == 0 && after.completed == 2 &&
      after.completed_backing.requested == ready.completed_backing.requested + output.bytes.requested &&
      ValidateRelightInputs(results[0], world, catalog, true) == RelightInputValidation::Current &&
      ValidateRelightInputs(results[1], world, catalog, true) == RelightInputValidation::Current &&
      retired.captures == 0 && retired.completed == 0 && UPipelineAdmission::Get().WorkSlotsInUse() == 0;
  std::cout << "relight_working_storage exact=" << exact << ' ' << record << '\n';
  return exact;
}

bool TestDeferredRelightPressure()
{
  using namespace cutum;
  using namespace std::chrono_literals;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetVerticalProfile({-48, -1, -32});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncRelightBuilder builder(1);
  RelightRetryQueue deferred;
  RelightJobSpec spec;
  spec.job_id = 9901;
  spec.block_positions = {{-24, -40, -40}};
  spec.min_world_y = -48;
  spec.max_world_y = -33;
  spec.column_center_only = true;
  spec.known_air_output_sections = {{-2, -3, -3}};
  spec.finalize_pending_gate = false;
  spec.follows_terrain_column_lifetime = true;
  auto &admission = UPipelineAdmission::Get();
  struct RestoreLimit {
    size_t cap;
    ~RestoreLimit() { UPipelineAdmission::Get().SetWorkSlotCap(cap); }
  } restore{admission.ReadReservations().work_slot_limit};
  admission.SetWorkSlotCap(0);
  builder.EnqueueJob(world, spec, registry);

  auto same = spec;
  same.job_id = 9902;
  const bool builder_owns = builder.HasDeferredColumnRequest(same);
  builder.TransferDiscardedJobs(deferred);
  const bool world_owns = deferred.ContainsColumnRequest(same);
  bool distinguishes = true;
  for (int variant = 0; variant < 6; ++variant)
  {
    auto other = same;
    switch (variant)
    {
      case 0: other.min_world_y += CHUNK_SIZE; other.max_world_y += CHUNK_SIZE; break;
      case 1: other.include_block_light = false; break;
      case 2: other.finalize_pending_gate = true; break;
      case 3: other.light_sample_output_sections = {{-2, -1, -3}}; break;
      case 4: other.visible_draw_gate_repair = true; break;
      case 5: other.follows_terrain_column_lifetime = false; break;
    }
    distinguishes &= !deferred.ContainsColumnRequest(other);
  }

  const auto initial = deferred.InspectStorage();
  size_t calls = 0;
  const auto attempt = [&](const RelightJobSpec &request) {
    ++calls;
    return builder.SubmitDeferredJob(world, request, same.job_id, registry);
  };
  observation::Counts blocked;
  {
    observation::Scope fail(0);
    deferred.Drain(16, attempt);
    blocked = observation::Snapshot();
  }
  const bool still_owned = calls == 1 && deferred.Size() == 1 &&
      deferred.InspectStorage().requested == initial.requested &&
      !builder.HasPendingWork() && admission.WorkSlotsInUse() == 0;
  admission.SetWorkSlotCap(1);
  bool allocation_refused = false;
  {
    observation::Scope fail(0);
    try { deferred.Drain(1, attempt); }
    catch (const std::bad_alloc &) { allocation_refused = true; }
  }
  const bool slot_returned = allocation_refused && deferred.Size() == 1 &&
      admission.WorkSlotsInUse() == 0 && !builder.HasPendingWork();
  deferred.Drain(1, attempt);
  const bool idle = builder.WaitIdleFor(5s);
  const auto returned = builder.DrainCompleted(1);
  const bool delivered = idle && returned.size() == 1 &&
      SameRequest(returned.front().retry_spec, same) && returned.front().chunks.size() == 1 &&
      deferred.Empty() && !builder.HasPendingWork() && admission.WorkSlotsInUse() == 0;
  const bool exact = builder_owns && world_owns && distinguishes && still_owned &&
      blocked.attempts == 0 && slot_returned && delivered;
  std::cout << "relight_retry_pressure exact=" << exact << " builder_owned=" << builder_owns
            << " world_owned=" << world_owns << " shape_distinct=" << distinguishes
            << " blocked_allocations=" << blocked.attempts
            << " original_retained=" << still_owned << " refunded=" << slot_returned
            << " delivered=" << delivered << " attempts=" << calls << '\n';
  return exact;
}

bool TestStaleReadRetries()
{
  using namespace cutum;
  using namespace std::chrono_literals;
  using Clock = RelightRetryTiming::Clock;
  const auto start = Clock::time_point{} + 1s;
  RelightRetryTiming timing;
  timing.last_compute_ms = 0.5f;
  timing.RejectReadSet(start);
  if (timing.stale_reads != 1 || timing.not_before != start || timing.FitsInline(start, start + 1s))
    return false;
  timing.RejectReadSet(start);
  if (timing.not_before != start + 16ms || timing.FitsInline(start + 16ms, start + 1s))
    return false;
  timing.RejectReadSet(start + 16ms);
  const auto due = start + 48ms;
  if (timing.not_before != due || timing.FitsInline(due - 1ms, due + 1s) ||
      timing.FitsInline(due, due + 999us) || !timing.FitsInline(due, due + 1ms)) return false;
  auto saturated = timing;
  for (int i = 0; i < 300; ++i) saturated.RejectReadSet(start);
  if (saturated.stale_reads != 255 || saturated.not_before != start + 64ms) return false;

  RelightRetryQueue queue;
  const auto make = [&](uint64_t id, bool wait) {
    RelightJobSpec job;
    job.job_id = id;
    job.follows_terrain_column_lifetime = true;
    if (wait) job.retry_timing = timing;
    return job;
  };
  queue.Append({make(1, true), make(2, true), make(3, false), make(4, true)});
  queue.RetireTerrainColumns(1, [](const auto &) { return false; });
  queue.Append({make(5, false)});
  const auto early = due - 1ms;
  std::vector<uint64_t> seen;
  const auto take = [&](const auto &job) { seen.push_back(job.job_id); return true; };
  queue.Suspend();
  queue.DrainAt(3, early, take);
  queue.Resume();
  if (!seen.empty()) return false;
  queue.DrainAt(2, early, [](const auto &) { return false; });
  try { queue.DrainAt(2, early, [](const auto &) -> bool { throw std::bad_alloc{}; }); }
  catch (const std::bad_alloc &) {}
  if (queue.Size() != 5) return false;
  queue.DrainAt(2, early, take);
  const auto remaining = queue.RetireTerrainColumns(9, [](const auto &job) { return job.job_id == 4; });
  if (remaining.visited != 2 || remaining.retired != 1 || seen != std::vector<uint64_t>{3, 5})
    return false;
  queue.DrainAt(3, due, take);
  if (!queue.Empty() || seen != std::vector<uint64_t>{3, 5, 1, 2}) return false;

  // A blocked worker distinguishes actual inline computation from queueing.
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetVerticalProfile({-48, -1, -32});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncRelightBuilder builder(1);
  RelightJobSpec spec;
  spec.block_positions = {{-24, -40, -40}};
  spec.min_world_y = -48;
  spec.max_world_y = -33;
  spec.column_center_only = true;
  spec.known_air_output_sections = {{-2, -3, -3}};
  spec.retry_timing = timing;
  spec.retry_timing.not_before = Clock::now();
  std::promise<void> entered, release;
  auto started = entered.get_future();
  AsyncRelightLifecycleTestAccess::BlockWorker(builder, entered, release.get_future().share());
  const bool blocked = started.wait_for(5s) == std::future_status::ready;
  const auto submit = [&](uint64_t id, Clock::time_point deadline) {
    return AsyncRelightLifecycleTestAccess::SubmitRetry(builder, world, spec, id, registry, deadline);
  };
  const bool immediate = blocked && submit(9901, Clock::now() + 5s) &&
      builder.GetCompletedSize() == 1 && builder.GetQueuedJobCount() == 0;
  auto first = builder.DrainCompleted(1);
  const bool expired = submit(9902, Clock::now()) && builder.GetCompletedSize() == 0 &&
                       builder.GetQueuedJobCount() == 1;
  release.set_value();
  if (!builder.WaitIdleFor(5s)) return false;
  auto second = builder.DrainCompleted(1);
  auto expected = spec;
  expected.job_id = 9901;
  spec.job_id = 9902;
  const bool exact = first.size() == 1 && second.size() == 1 &&
      first.front().job_id == 9901 && second.front().job_id == 9902 &&
      first.front().retry_spec.retry_timing.stale_reads == 3 &&
      second.front().retry_spec.retry_timing.stale_reads == 3 &&
      SameRequest(first.front().retry_spec, expected) && SameRequest(second.front().retry_spec, spec) &&
      !builder.HasPendingWork() && UPipelineAdmission::Get().WorkSlotsInUse() == 0;
  std::cout << "stale_read_retry inline=" << immediate << " expired_async=" << expired
            << " exact=" << exact << '\n';
  return immediate && expired && exact;
}

bool TestDeferredRelightRetirement()
{
  using namespace cutum;
  RelightRetryQueue queue;
  const auto terrain = [](uint64_t id) {
    RelightJobSpec job;
    job.job_id = id;
    job.column_center_only = true;
    job.block_positions = {{0, -48, 0}};
    job.follows_terrain_column_lifetime = true;
    return job;
  };
  RelightJobSpec explicit_air = terrain(4);
  explicit_air.follows_terrain_column_lifetime = false;
  explicit_air.known_air_output_sections = {{1, -3, 0}};
  RelightJobSpec player;
  player.job_id = 5;
  player.block_positions = {{0, -48, 0}, {16, -48, 0}};
  queue.Append({terrain(1), terrain(2), terrain(3), explicit_air, player});
  queue.RetireTerrainColumns(1, [](const RelightJobSpec &) { return false; });
  const auto unowned = [](const RelightJobSpec &job) { return job.job_id != 3; };

  bool bounded = true;
  size_t retired = 0, attempts = 0;
  for (uint64_t id = 6; id <= 10; ++id)
  {
    std::list<RelightJobSpec> incoming{terrain(id)};
    queue.Append(incoming);
    observation::Scope fail(0);
    const auto step = queue.RetireTerrainColumns(1, unowned);
    bounded &= step.visited == 1;
    retired += step.retired;
    attempts += observation::Snapshot().attempts;
  }
  // Jobs 2 and 1 retire, even though jobs kept arriving after the first pass.
  const bool old_revisited = retired == 2 && queue.Size() == 8;
  queue.Suspend();
  const auto suspended = queue.RetireTerrainColumns(8, unowned);
  const bool held = suspended.visited == 0 && queue.Size() == 8;
  queue.Resume();

  uint64_t first = 0;
  queue.Drain(1, [&](const RelightJobSpec &job) {
    first = job.job_id;
    return false;
  });
  const bool refused = first == 3 && queue.Size() == 8;
  queue.Drain(1, [](const RelightJobSpec &) { return true; });
  queue.Append({terrain(11)});
  const auto tail = queue.RetireTerrainColumns(8, unowned);
  const auto next = queue.RetireTerrainColumns(8, unowned);
  const bool splice_and_drain = tail.visited == 7 && tail.retired == 5 &&
      next.visited == 3 && next.retired == 1;
  std::vector<uint64_t> survivors;
  queue.Drain(8, [&](const RelightJobSpec &job) {
    survivors.push_back(job.job_id);
    return true;
  });
  const bool explicit_fifo = queue.Empty() && survivors == std::vector<uint64_t>{4, 5};

  queue.Append({terrain(12), terrain(13)});
  queue.RetireTerrainColumns(1, unowned);
  queue.Clear();
  queue.Append({terrain(14)});
  const auto restarted = queue.RetireTerrainColumns(1, unowned);
  const bool reset = restarted.visited == 1 && restarted.retired == 1 && queue.Empty();
  std::cout << "relight_retry_retirement bounded=" << bounded << " old_revisited=" << old_revisited
            << " allocations=" << attempts << " suspended=" << held << " refused=" << refused
            << " splice_and_drain=" << splice_and_drain << " explicit_fifo=" << explicit_fifo
            << " reset=" << reset << '\n';
  return bounded && old_revisited && attempts == 0 && held && refused &&
      splice_and_drain && explicit_fifo && reset;
}
}

#include "Test/CatalogRelightQueueOwners.h"

int main(int argc,char **argv)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  // Environment flags are process-constant and cached on first use.
  if (argc == 2 && std::string_view(argv[1]) == "--working-storage")
  {
    _putenv_s("CUBATARIUM_WORLD_MEMORY_PHASES", "1");
    return TestWorkingStorageHandoff() ? 0 : 1;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-domain")
    return TestCaptureDomain() ? 0 : 1;
  if (argc == 2 && std::string_view(argv[1]) == "--retry-pressure")
    return TestDeferredRelightPressure() ? 0 : 1;
  if (argc == 2 && std::string_view(argv[1]) == "--air-field-install")
    return TestAirFieldInstall() ? 0 : 1;
  if (argc == 2 && std::string_view(argv[1]) == "--retry-retirement")
    return TestDeferredRelightRetirement() && TestStaleReadRetries() ? 0 : 1;
  if (argc == 2 && std::string_view(argv[1]) == "--compute-storage")
  {
    const bool cpu = TestComputeStorage(false);
    const bool fallback = TestComputeStorage(true);
    return cpu && fallback ? 0 : 1;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--storage")
  {
    _putenv_s("CUBATARIUM_RELIGHT_AUDIT", "0");
    _putenv_s("CUBATARIUM_ASYNC_RELIGHT_STORAGE_DIAGNOSTICS", "1");
    (void)IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
    const bool captured = TestPublicationStorage(true);
    const bool world = TestPublicationStorage(false);
    return captured && world ? 0 : 1;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--resize")
  {
    _putenv_s("CUBATARIUM_RELIGHT_AUDIT", "0");
    const bool ring = TestWrappedRelightResize();
    const bool ceiling = TestRelightCompletedCeiling();
    return ring && ceiling ? 0 : 1;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--overflow-refusal")
  {
    _putenv_s("CUBATARIUM_RELIGHT_AUDIT", "0");
    _putenv_s("CUBATARIUM_ASYNC_RELIGHT_STORAGE_DIAGNOSTICS", "1");
    const bool captured = TestRelightOverflowRefusal(true, true);
    const bool world = TestRelightOverflowRefusal(false, true);
    const bool lossless = TestRelightOverflowRefusal(false, false);
    return captured && world && lossless ? 0 : 1;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--pipeline-storage")
  {
    _putenv_s("CUBATARIUM_RELIGHT_AUDIT", "0");
    _putenv_s("CUBATARIUM_RELIGHT_CENSUS", "1");
    return TestPipelineStorageCheckpoint() ? 0 : 1;
  }
  _putenv_s("CUBATARIUM_RELIGHT_AUDIT", "1");
  if(argc==3 && std::string(argv[1])=="--catalog-queue-owners")return TestCatalogRelightQueueOwners(argv[2]);
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  UBlockRegistry registry(nullptr, definitions);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions.get());
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncRelightBuilder builder(1);
  std::promise<void> entered, release;
  auto started = entered.get_future();
  AsyncRelightLifecycleTestAccess::BlockWorker(
      builder, entered, release.get_future().share());
  if (started.wait_for(5s) != std::future_status::ready)
  {
    release.set_value();
    std::cerr << "FAIL: scheduling barrier timeout\n";
    return 2;
  }
  RelightJobSpec spec;
  spec.job_id = 9101;
  spec.block_positions = {{4, -40, 4}};
  spec.min_world_y = -48;
  spec.max_world_y = -33;
  spec.include_skylight = false;
  spec.finalize_pending_gate = false;
  spec.known_air_output_sections = {{1, -3, 0}};
  spec.light_sample_output_sections = {{0, -3, 0}};
  spec.include_known_air_outputs = true;
  spec.column_center_only = true;
  spec.visible_draw_gate_repair = true;
  builder.EnqueueJob(world, spec, registry);
  const bool queued = builder.GetQueuedJobCount() == 1 &&
                      builder.HasInFlightJob(spec.job_id);
  builder.CancelPending();
  release.set_value();
  if (!queued || !builder.WaitIdleFor(5s))
  {
    std::cerr << "FAIL: queued cancellation precondition or idle timeout\n";
    return 2;
  }
  auto recovered = builder.TakeDiscardedJobs();
  if (recovered.size() != 1 || !SameRequest(recovered.front(), spec) ||
      !builder.TakeDiscardedJobs().empty())
  {
    std::cerr << "FAIL: queued cancel did not return exact obligation once\n";
    return 1;
  }
  // Recapture and run the real successor, then validate and install its output.
  recovered.front().job_id = 9102;
  RelightRetryQueue deferred;
  deferred.Append(recovered);
  deferred.Suspend();
  int submissions = 0;
  auto submit = [&](const RelightJobSpec &request) {
    builder.EnqueueJob(world, request, registry);
    ++submissions;
    return true;
  };
  deferred.Drain(8, submit);
  if (submissions || deferred.Size() != 1 || builder.HasPendingWork()) return 1;
  deferred.Resume();
  deferred.Drain(0, submit);
  deferred.Drain(1, [](const RelightJobSpec &) { return false; });
  if (submissions || deferred.Size() != 1) return 1;
  deferred.Drain(1, submit);
  if (submissions != 1 || !deferred.Empty()) return 1;
  if (!builder.WaitIdleFor(5s)) return 2;
  auto results = builder.DrainCompleted(1);
  if (results.size() != 1 || !results.front().inputs_complete ||
      !SameRequest(results.front().retry_spec, recovered.front()) ||
      ValidateRelightInputs(results.front(), world,
          registry.GetDefinitionsCatalogSnapshot(), true) !=
          RelightInputValidation::Current || results.front().chunks.empty())
  {
    std::cerr << "FAIL: cancelled request successor not current/complete\n";
    return 1;
  }
  for (const auto &chunk : results.front().chunks)
    InstallComputedLight(world, chunk, false, true);
  if (!world.GetChunkManager().GetSectionLightField({0, -3, 0}))
  {
    std::cerr << "FAIL: successor did not publish requested AIR field\n";
    return 1;
  }
  builder.CancelPending();
  if (!builder.TakeDiscardedJobs().empty()) return 1;

  spec.job_id = 9103;
  builder.EnqueueJob(world, spec, registry);
  if (!builder.WaitIdleFor(5s) || builder.GetCompletedSize() != 1) return 2;
  observation::Counts cancel_handoff;
  {
    observation::Scope fail(0);
    builder.CancelPending();
    builder.TransferDiscardedJobs(deferred);
    cancel_handoff = observation::Snapshot();
  }
  const bool one_cancelled = deferred.Size() == 1;
  bool exact_cancelled = false;
  deferred.Drain(1, [&](const RelightJobSpec &retry) {
    exact_cancelled = SameRequest(retry, spec);
    return true;
  });
  if (!one_cancelled || !exact_cancelled || !deferred.Empty() || cancel_handoff.attempts != 0 ||
      !builder.DrainCompleted(8).empty() ||
      !builder.TakeDiscardedJobs().empty()) return 1;
  std::cout << "relight_cancel_handoff ready_retired=1 exact=1 allocation_attempts=0 PASS\n";

  builder.SetCompletedCapacity(1);
  spec.job_id = 9104;
  builder.EnqueueJob(world, spec, registry);
  if (!builder.WaitIdleFor(5s)) return 2;
  auto second = spec;
  second.job_id = 9105;
  builder.EnqueueJob(world, second, registry);
  if (!builder.WaitIdleFor(5s)) return 2;
  recovered = builder.TakeOverflowJobs();
  if (recovered.size() != 1 || !SameRequest(recovered.front(), spec) ||
      !builder.TakeOverflowJobs().empty()) return 1;
  builder.CancelPending();
  recovered = builder.TakeDiscardedJobs();
  if (recovered.size() != 1 || !SameRequest(recovered.front(), second)) return 1;

  // Pause the old worker while its same-ID successor fills the current ring.
  UAsyncRelightBuilder overlapping(2);
  overlapping.SetCompletedCapacity(1);
  std::promise<void> running_entered, running_release;
  auto running_started = running_entered.get_future();
  RunningEntered = &running_entered;
  RunningRelease = running_release.get_future().share();
  spec.job_id = 9106;
  overlapping.EnqueueJob(world, spec, registry);
  if (running_started.wait_for(5s) != std::future_status::ready)
  {
    running_release.set_value();
    overlapping.WaitIdleFor(5s);
    return 2;
  }
  overlapping.CancelPending();
  const auto cancelled_inputs = overlapping.ReadWorkerInputs();
  const auto retained = overlapping.InspectDispatchStorage();
  recovered = overlapping.TakeDiscardedJobs();
  const bool exact_running = recovered.size() == 1 &&
                             SameRequest(recovered.front(), spec);
  std::promise<void> second_entered, second_release;
  auto second_started = second_entered.get_future();
  AsyncRelightLifecycleTestAccess::BlockWorker(
      overlapping, second_entered, second_release.get_future().share());
  if (second_started.wait_for(5s) != std::future_status::ready)
  {
    second_release.set_value();
    running_release.set_value();
    overlapping.WaitIdleFor(5s);
    return 2;
  }
  overlapping.EnqueueJob(world, spec, registry);
  const auto both = overlapping.ReadWorkerInputs();
  const auto first = cancelled_inputs.Upper();
  const auto sum = both.Upper();
  bool passive = true;
  {
    observation::Scope deny(0);
    for (int i=0; i<8; ++i)
    {
      const auto input = overlapping.ReadWorkerInputs().Upper();
      const auto jobs = overlapping.InspectDispatchStorage();
      passive &= jobs && jobs->active == 2 && jobs->world == 1 && jobs->precaptured == 0 &&
                 jobs->inputs == 2;
      passive &= input && input->targets==6;
    }
    passive &= observation::Snapshot().attempts==0;
  }
  const bool charged = passive && cancelled_inputs.Count()==1 && first && first->targets==3 &&
      both.Count()==2 && sum && sum->positions==2 && sum->air==2 && sum->samples==2 &&
      sum->targets==6 && sum->columns==6 && sum->all_reads==2*first->all_reads &&
      sum->immediate_reads==2*first->immediate_reads;
  second_release.set_value();
  const auto ready_deadline = std::chrono::steady_clock::now() + 5s;
  while (overlapping.GetCompletedSize() == 0 && std::chrono::steady_clock::now() < ready_deadline)
    std::this_thread::yield();
  const bool successor_ready = overlapping.GetCompletedSize() == 1;
  running_release.set_value();
  if (!overlapping.WaitIdleFor(5s)) return 2;
  RunningEntered = nullptr;
  RunningRelease = {};
  const bool successor_tracked = overlapping.HasInFlightJob(spec.job_id);
  const auto retired_inputs = overlapping.ReadWorkerInputs();
  const auto retired_jobs = overlapping.InspectDispatchStorage();
  if (!retained || retained->inputs != 1 || retained->active != 1 || retained->world ||
      !retired_jobs || retired_jobs->inputs || retired_jobs->active ||
      !charged || retired_inputs.Count() || !retired_inputs.Upper() ||
      retired_inputs.Upper()->all_reads)
  {
    std::cerr << "FAIL: physical worker inputs across cancellation\n";
    return 1;
  }
  RelightInputTotals totals;
  totals.Retain(*first);
  totals.Retain({});
  if (totals.Upper()) return 1;
  totals.Release({});
  if (!totals.Upper() || totals.Upper()->targets!=3) return 1;
  auto huge = *first;
  huge.targets = UINT64_MAX-2;
  totals.Retain(huge);
  if (totals.Upper()) return 1;
  totals.Release(huge);
  if (totals.Upper()) return 1;
  totals.Release(*first);
  if (!totals.Upper() || totals.Count()) return 1;
  std::cout << "relight_worker_inputs cancelled=" << first->targets << " overlap="
            << sum->targets << " retired=0 totals_bytes=" << sizeof(totals)
            << " slot_input_bytes=" << sizeof(std::optional<RelightCaptureInputDomain>) << " PASS\n";
  results = overlapping.DrainCompleted(8);
  if (!exact_running || !successor_ready || !successor_tracked || results.size() != 1 ||
      results.front().submitEpoch != overlapping.SubmitEpoch() ||
      !SameRequest(results.front().retry_spec, spec) ||
      overlapping.GetCompletedDiscardedOverflow() != 0 || overlapping.GetDiscardedLateCount() != 1 ||
      !overlapping.TakeDiscardedJobs().empty() || !overlapping.TakeOverflowJobs().empty() ||
      overlapping.HasPendingWork())
  {
    std::cerr << "FAIL: late completion duplicated debt or retired successor\n";
    return 1;
  }
  std::cout << "relight_late_publication ready_successor=1 stale_retired=1 overflow=0 PASS\n";
  deferred.Append({spec, second});
  deferred.Drain(1, [](const RelightJobSpec &) { return true; });
  if (deferred.Size() != 1) return 1;
  // Replacement world retires old obligations instead of replaying them.
  deferred.Clear();
  deferred.Drain(8, submit);
  if (!deferred.Empty() || submissions != 1) return 1;
  spec.job_id=9201;
  UPipelineAdmission::Get().SetWorkSlotCap(0);
  builder.EnqueueJob(world,spec,registry);
  if(!builder.WaitIdleFor(5s)) return 2;
  const bool debt_visible=builder.HasPendingWork();
  auto refused=builder.TakeDiscardedJobs();
  const bool refused_exact=debt_visible && refused.size()==1 && SameRequest(refused.front(),spec) &&
      !builder.HasInFlightJob(spec.job_id) && builder.GetCompletedSize()==0 &&
      builder.GetQueuedJobCount()==0 && UPipelineAdmission::Get().WorkSlotsInUse()==0;
  UPipelineAdmission::Get().SetWorkSlotCap(8);
  if(!refused_exact) {
    std::cerr << "FAIL: denied relight work slot bypassed admission or lost exact retry\n";
    return 1;
  }
  builder.EnqueueJob(world,refused.front(),registry);
  if(!builder.WaitIdleFor(5s)) return 2;
  auto admitted=builder.DrainCompleted(1);
  if(admitted.size()!=1 || !SameRequest(admitted.front().retry_spec,spec) ||
      !builder.TakeDiscardedJobs().empty() || UPipelineAdmission::Get().WorkSlotsInUse()!=0) return 1;
  std::cout << "relight_work_slot_refusal exact_retry=1 no_bypass=1 successor=1 PASS\n";
  std::promise<void> pool_entered,pool_release;
  auto pool_started=pool_entered.get_future();
  AsyncRelightLifecycleTestAccess::BlockWorker(builder,pool_entered,pool_release.get_future().share());
  if(pool_started.wait_for(5s)!=std::future_status::ready) { pool_release.set_value(); return 2; }
  AsyncRelightLifecycleTestAccess::FillPendingSlot(builder);
  spec.job_id=9202;
  builder.EnqueueJob(world,spec,registry);
  const auto pool_refused=builder.TakeDiscardedJobs();
  const bool pool_exact=pool_refused.size()==1 && SameRequest(pool_refused.front(),spec) &&
      !builder.HasInFlightJob(spec.job_id) && builder.GetQueuedJobCount()==1 &&
      UPipelineAdmission::Get().WorkSlotsInUse()==0;
  pool_release.set_value();
  if(!builder.WaitIdleFor(5s)) return 2;
  if(!pool_exact) { std::cerr << "FAIL: relight pool refusal loses request or leaks owner\n"; return 1; }
  builder.CancelPending();
  if(!builder.TakeDiscardedJobs().empty()) return 1;
  builder.EnqueueJob(world,pool_refused.front(),registry);
  if(!builder.WaitIdleFor(5s)) return 2;
  auto pool_successor=builder.DrainCompleted(1);
  if(pool_successor.size()!=1 || !SameRequest(pool_successor.front().retry_spec,spec)) return 1;
  spec.job_id=9203;
  UPipelineAdmission::Get().SetWorkSlotCap(0);
  builder.Enqueue(UChunkRelightSnapshot::Capture(world,spec),registry);
  const auto legacy_refused=builder.TakeDiscardedJobs();
  UPipelineAdmission::Get().SetWorkSlotCap(8);
  if(legacy_refused.size()!=1 || !SameRequest(legacy_refused.front(),spec) ||
      builder.HasPendingWork() || UPipelineAdmission::Get().WorkSlotsInUse()!=0) return 1;
  std::cout << "relight_pool_refusal exact_retry=1 no_ghost=1 successor=1 legacy_no_bypass=1 PASS\n";
  std::cout << "PASS: queued/completed cancel and overflow retain exact requests; "
               "successor validates and installs AIR field; running cancel "
               "late completion does not retire same-ID successor\n";
  return 0;
}
