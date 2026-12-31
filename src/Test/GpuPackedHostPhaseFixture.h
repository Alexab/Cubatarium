#pragma once

#include "Test/GpuPackedAsyncRangeFixture.h"
#include <filesystem>
#include <fstream>

namespace cutum::gpu_packed_host_phase_fixture
{
using namespace packed_host_phase;
using gpu_packed_kick_fixture::Check;
using gpu_packed_kick_fixture::Ticket;

struct Seed
{
  Palette palette;
  int staging_index{-1};
  uint64_t staging_generation{};
};

struct Witness
{
  Sample before, after, delivery;
  observation::Counts start, stop;
  bool has_delivery{};
};

inline size_t LeaseCount(const Pipeline &pipeline)
{
  return std::count_if(pipeline.leases.begin(), pipeline.leases.end(),
                       [](uint64_t generation) { return generation != 0; });
}

inline const char *OwnerName(PaletteOwner owner)
{
  switch (owner)
  {
  case PaletteOwner::Pending: return "gpu_pending";
  case PaletteOwner::Delivery: return "packed_delivery";
  case PaletteOwner::Outside: return "outside";
  }
  return "outside";
}

struct Driver
{
  explicit Driver(std::ostream &output) : Output(output) {}

  std::ostream &Output;
  Check expect{};
  UGpuMeshPipeline *pipeline{};
  uint64_t job{};
  bool fill_ring{};
  size_t prefix{}, used{}, sequence{};
  std::array<Witness, 8> witness;
  Witness open;
  std::array<Seed, 8> seeds;
  std::array<Ticket, 7> external;

  static void Begin(void *context, Check expect, UGpuMeshPipeline &pipeline,
                    const ChunkMeshSnapshot &snapshot, UBlockRegistry &registry,
                    const BlockDefinitionCatalog *catalog, uint64_t job,
                    bool same_drain, size_t prefix)
  {
    auto &self = *static_cast<Driver *>(context);
    self.expect = expect;
    self.pipeline = &pipeline;
    self.job = job;
    self.fill_ring = same_drain && prefix == 0;
    self.prefix = prefix;
    self.used = 0;
    self.seeds = {};
    self.open = {};
    expect(!Observe, "only one phase observer is installed on the render thread");
    if (self.fill_ring)
    {
      auto &allocator = pipeline.GetAllocator();
      for (auto &ticket : self.external)
      {
        const auto staging = allocator.AllocateStagingSlot(false);
        expect(staging >= 0 && pipeline.KickComputePasses(
                   snapshot, registry, snapshot.coord, staging, ticket, catalog) &&
                   pipeline.OwnsReadbackSlot(ticket) && ticket.fence &&
                   allocator.OwnsStagingSlot(ticket.slotKey),
               "seven independent direct submissions seed live palette and staging owners");
        self.SeedTicket(ticket);
      }
      expect(LeaseCount(pipeline.InspectPackedHostPipeline()) == 7,
             "the cache will admit its next packed job with seven real leases");
    }
    Context = &self;
    Observe = &Record;
  }

  static void SeedExisting(void *context, const Ticket &ticket)
  {
    static_cast<Driver *>(context)->SeedTicket(ticket);
  }

  void SeedTicket(const Ticket &ticket)
  {
    const auto palette = UGpuMeshPipeline::InspectPackedHostPalette(ticket);
    expect(pipeline->OwnsReadbackSlot(ticket) && palette.index >= 0 && palette.id &&
               palette.capacity == kGpuBlockTypePaletteCapacity,
           "an actual submitted ticket supplies the independent seed keys and vector capacity");
    seeds[palette.index] = {palette, ticket.slotKey.Index(), ticket.slotKey.Generation()};
  }

  static void Record(void *context, const Sample &sample) noexcept
  {
    auto &self = *static_cast<Driver *>(context);
    if (sample.job != self.job)
      return;
    if (sample.point == Point::KickBefore || sample.point == Point::FinishBefore)
    {
      self.open = {};
      self.open.before = sample;
      std::lock_guard lock(observation::StateMutex);
      self.open.start = observation::State;
      if (observation::State.active)
      {
        observation::State.peak = observation::State.live;
        observation::State.max_request = 0;
      }
      return;
    }
    if (sample.point == Point::Delivery)
    {
      if (!self.used)
        std::abort();
      auto &last = self.witness[self.used - 1];
      last.delivery = sample;
      last.has_delivery = true;
      return;
    }
    if (sample.point == Point::FinishAfter &&
        (sample.range_kind == RangeKind::None ||
         (sample.outcome != Outcome::Ready && sample.outcome != Outcome::AllocationDeferred)))
      return;
    if (self.used == self.witness.size())
      std::abort();
    self.open.after = sample;
    self.open.stop = observation::Snapshot();
    self.witness[self.used++] = self.open;
  }

  static void CheckNinth(void *context, const ChunkMeshSnapshot &snapshot,
                         UBlockRegistry &registry, const BlockDefinitionCatalog *catalog)
  {
    auto &self = *static_cast<Driver *>(context);
    if (!self.fill_ring)
      return;
    const auto &retained = self.witness[self.used - 1].after;
    self.expect(retained.outcome == Outcome::AllocationDeferred &&
                    LeaseCount(retained.pipeline) == 8,
                "the refused range allocation leaves all eight real leases live");
    auto &allocator = self.pipeline->GetAllocator();
    const auto staging = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
    self.expect(staging.IsValid(), "a ninth Kick brings valid distinct staging");
    Witness result;
    result.before = retained;
    result.before.point = Point::KickBefore;
    result.before.outcome = Outcome::Pending;
    result.before.range_kind = RangeKind::None;
    result.before.staging_index = staging.Index();
    result.before.staging_generation = staging.Generation();
    result.before.staging_storage = reinterpret_cast<uintptr_t>(staging.StorageIdentity());
    result.before.candidate = {};
    result.before.pipeline = self.pipeline->InspectPackedHostPipeline();
    Ticket denied;
    gpu_packed_kick_fixture::KickDriverCalls calls;
    {
      std::lock_guard lock(observation::StateMutex);
      result.start = observation::State;
      observation::State.active = true;
      observation::State.peak = observation::State.live;
      observation::State.max_request = 0;
    }
    const bool kicked = self.pipeline->KickComputePasses(
        snapshot, registry, snapshot.coord, staging.Index(), denied, catalog);
    result.stop = observation::Snapshot();
    {
      std::lock_guard lock(observation::StateMutex);
      observation::State.active = false;
    }
    result.after = result.before;
    result.after.point = Point::KickAfter;
    result.after.outcome = Outcome::RingFull;
    result.after.pipeline = self.pipeline->InspectPackedHostPipeline();
    self.expect(!kicked && calls.NoSubmission() && !denied.valid &&
                    result.start.attempts == result.stop.attempts &&
                    result.start.live == result.stop.live &&
                    result.before.pipeline.leases == result.after.pipeline.leases &&
                    allocator.OwnsStagingSlot(staging),
                "full ring denies its ninth attempt before private allocations or GL work");
    self.expect(allocator.ReleaseStagingSlot(staging), "the ninth caller retires only its own staging");
    self.witness[self.used++] = result;
  }

  const Palette &PaletteAt(const Sample &sample, size_t index) const
  {
    const auto &in_cache = sample.cache_palettes[index];
    return in_cache.id ? in_cache : seeds[index].palette;
  }

  void ValidateTransfer(const Witness &row) const
  {
    const auto &before = row.before;
    const auto &delivery = row.delivery;
    const auto &from = before.owner_children;
    const auto &prior = before.delivery_children;
    const auto &to = delivery.delivery_children;
    expect(before.delivery_owner && before.delivery_owner == delivery.delivery_owner &&
               before.gpu_pending_count == 1 && delivery.gpu_pending_count == 0 &&
               before.gpu_pending.requested == before.gpu_pending_queue_bytes + from.bytes &&
               delivery.gpu_pending.requested == delivery.gpu_pending_queue_bytes,
           "the exact ready packet leaves the individually measured pending deque backing");
    expect(from.result_credit_id && from.gpu_credit_id && from.result_credit_id != from.gpu_credit_id &&
               from.result_credit_id == to.result_credit_id && from.gpu_credit_id == to.gpu_credit_id &&
               from.result_credit_bytes == to.result_credit_bytes && from.gpu_credit_bytes == to.gpu_credit_bytes &&
               from.palette.id == to.palette.id && from.palette.bytes == to.palette.bytes &&
               from.palette.capacity == to.palette.capacity &&
               from.cross_entries == 0 && prior.cross_entries == 0 && to.cross_entries == 0 &&
               from.cross_bytes == to.cross_bytes && from.bytes == to.bytes &&
               !prior.result_credit_id && !prior.gpu_credit_id && !prior.palette.id &&
               before.delivery_range_bytes == 0,
           "the same palette, both guard allocations and cross backing replace the prior idle packet");
    expect(before.packed_delivery.requested >= prior.bytes &&
               delivery.delivery_range_bytes == delivery.range.requested &&
               delivery.packed_delivery.requested == before.packed_delivery.requested - prior.bytes +
                                                         to.bytes + delivery.range.requested,
           "delivery includes exactly the transferred packet backing and the new range once");
  }

  void Validate(const Witness &row) const
  {
    const auto &before = row.before;
    const auto &after = row.after;
    const bool is_kick = before.point == Point::KickBefore;
    const auto kick_upper = GpuPackedKickRequestedHeap(kGpuBlockTypePaletteCapacity - 1);
    expect(before.pipeline.scratch.supported && !before.pipeline.scratch.overflow &&
               before.pipeline.scratch.requested == kick_upper.scratch_retained &&
               before.pipeline.identity && before.pipeline.context && before.pipeline.storage &&
               before.pipeline.staging_allocator && before.cache && before.world_epoch &&
               before.staging_storage && before.staging_storage == after.staging_storage &&
               before.job == after.job && before.capture_generation &&
               after.capture_generation == before.capture_generation && before.worker &&
               before.worker_completed == 0 && before.worker_in_flight == 0 &&
               before.published_range_id && before.published_range_id == after.published_range_id &&
               before.published_range.requested == after.published_range.requested,
           "the complete phase records one cache/context and an idle worker with retained backing");
    for (size_t i = 0; i < before.pipeline.leases.size(); ++i)
      if (before.pipeline.leases[i])
      {
        const auto &palette = PaletteAt(before, i);
        expect(palette.id && palette.index == static_cast<int>(i) &&
                   palette.generation == before.pipeline.leases[i] &&
                   palette.capacity == kGpuBlockTypePaletteCapacity &&
                   palette.bytes == kick_upper.ticket_palette,
               "each live lease names its exact source-derived vector backing once");
      }
    const auto peak = row.stop.peak >= row.start.live ? row.stop.peak - row.start.live : 0;
    if (is_kick && after.outcome == Outcome::Ready)
      expect(before.has_local_packet && before.local_result_credit && before.local_gpu_credit &&
                 before.local_cross_entries == 0 &&
                 before.local_cross_bytes + before.local_credit_bytes == before.local_packet.requested &&
                 LeaseCount(after.pipeline) == LeaseCount(before.pipeline) + 1 &&
                 after.candidate.id && after.candidate.bytes == kick_upper.ticket_palette &&
                 row.start.active && peak <= kick_upper.additional_peak,
             "admitted cache Kick adds one palette and only its unrepresented local child backing");
    if (!is_kick && after.outcome == Outcome::AllocationDeferred)
    {
      constexpr std::array<size_t, 3> requests{32, 48, 72};
      constexpr std::array<size_t, 3> peaks{0, 32, 80};
      expect(row.start.active && row.stop.refusals == row.start.refusals + 1 &&
                 row.stop.max_request == requests[prefix] * sizeof(GpuBlockDrawRange) &&
                 peak == peaks[prefix] * sizeof(GpuBlockDrawRange) &&
                 !after.range_id && before.candidate.id == after.candidate.id &&
                 before.pipeline.leases == after.pipeline.leases,
             "exact allocation prefix releases partial output and retains the same ticket backing");
    }
    if (!is_kick && after.outcome == Outcome::Ready)
    {
      expect(!before.range_id && row.has_delivery && after.range_id &&
                 after.range_id == row.delivery.range_id &&
                 after.range_capacity == row.delivery.range_capacity &&
                 after.range.requested == row.delivery.range.requested &&
                 before.candidate.id == after.candidate.id &&
                 after.candidate.id == row.delivery.candidate.id &&
                 row.delivery.packed_delivery.requested >=
                     row.delivery.range.requested + row.delivery.candidate.bytes &&
                 row.delivery.published_range_id == before.published_range_id &&
                 after.range_id != before.published_range_id &&
                 LeaseCount(before.pipeline) == LeaseCount(after.pipeline) + 1,
             "ready range backing moves to packed delivery once while its PBO lease retires");
      ValidateTransfer(row);
    }
  }

  static void WritePacket(std::ostream &out, const PacketChildren &packet)
  {
    out << "{\"bytes\":" << packet.bytes
        << ",\"cross_entries\":" << packet.cross_entries << ",\"cross_bytes\":" << packet.cross_bytes
        << ",\"palette_id\":" << packet.palette.id << ",\"palette_bytes\":" << packet.palette.bytes
        << ",\"palette_capacity\":" << packet.palette.capacity
        << ",\"result_credit_id\":" << packet.result_credit_id
        << ",\"result_credit_bytes\":" << packet.result_credit_bytes
        << ",\"gpu_credit_id\":" << packet.gpu_credit_id
        << ",\"gpu_credit_bytes\":" << packet.gpu_credit_bytes << '}';
  }

  static void WriteTransfer(std::ostream &out, const Witness &row)
  {
    if (!row.has_delivery)
    {
      out << "null";
      return;
    }
    const auto &before = row.before;
    const auto &delivery = row.delivery;
    out << "{\"delivery_owner\":" << delivery.delivery_owner
        << ",\"pending_count_before\":" << before.gpu_pending_count
        << ",\"pending_count_after\":" << delivery.gpu_pending_count
        << ",\"queue_bytes_before\":" << before.gpu_pending_queue_bytes
        << ",\"queue_bytes_after\":" << delivery.gpu_pending_queue_bytes
        << ",\"gpu_pending_after\":" << delivery.gpu_pending.requested
        << ",\"delivery_range_bytes_before\":" << before.delivery_range_bytes
        << ",\"pending_before\":";
    WritePacket(out, before.owner_children);
    out << ",\"delivery_before\":";
    WritePacket(out, before.delivery_children);
    out << ",\"delivery_after\":";
    WritePacket(out, delivery.delivery_children);
    out << '}';
  }

  void Write(const Witness &row, bool end_line = true)
  {
    const auto &before = row.before;
    const auto &after = row.after;
    const bool is_kick = before.point == Point::KickBefore;
    const auto name = is_kick ? "kick" : after.range_kind == RangeKind::Histogram ? "histogram" : "rle";
    const auto outcome = after.outcome == Outcome::RingFull ? "ring_full" :
                         after.outcome == Outcome::AllocationDeferred ? "allocation_deferred" : "ready";
    const auto upper = is_kick ? (after.outcome == Outcome::RingFull ? 0 :
            GpuPackedKickRequestedHeap(kGpuBlockTypePaletteCapacity - 1).additional_peak) :
        after.range_kind == RangeKind::Histogram ?
            UGpuMeshPipeline::HistogramRangeStorageUpper(kGpuBlockTypePaletteCapacity - 1).reallocation_peak.requested :
            UGpuMeshPipeline::OrdinaryRangeStorageUpper(UGpuMeshSlotAllocator::kMaxQuadsPerSlot).reallocation_peak.requested;
    const bool measured = row.start.active || after.outcome == Outcome::RingFull;
    const auto &key = is_kick ? after : before;
    const auto boolean = [](bool value) { return value ? "true" : "false"; };
    auto &out = Output;
    out << "{\"schema\":\"packed-host-phase.v1\",\"sequence\":" << ++sequence
        << ",\"pipeline\":" << before.pipeline.identity << ",\"context\":" << before.pipeline.context
        << ",\"readback_storage\":" << before.pipeline.storage
        << ",\"staging_allocator\":" << before.pipeline.staging_allocator
        << ",\"staging_storage\":" << before.staging_storage
        << ",\"cache\":" << before.cache << ",\"world_epoch\":" << before.world_epoch
        << ",\"frame\":" << before.frame << ",\"job\":" << before.job
        << ",\"capture_generation\":" << before.capture_generation
        << ",\"sample_stack_bytes\":" << sizeof(Sample) << ",\"pipeline_sample_bytes\":" << sizeof(Pipeline)
        << ",\"palette_sample_bytes\":" << sizeof(Palette) << ",\"observer_tls_bytes\":"
        << sizeof(Observe) + sizeof(Context) << ",\"recorder_stack_bytes\":" << sizeof(Driver)
        << ",\"operation\":\"" << name << "\",\"outcome\":\"" << outcome
        << "\",\"scratch_bytes\":" << before.pipeline.scratch.requested
        << ",\"leases_before\":" << LeaseCount(before.pipeline)
        << ",\"leases_after\":" << LeaseCount(after.pipeline) << ",\"palettes\":[";
    bool first = true;
    for (size_t i = 0; i < before.pipeline.leases.size(); ++i)
      if (before.pipeline.leases[i])
      {
        const auto &palette = PaletteAt(before, i);
        const auto &seed = seeds[i];
        if (!first)
          out << ',';
        first = false;
        out << "{\"id\":" << palette.id << ",\"bytes\":" << palette.bytes
            << ",\"capacity\":" << palette.capacity << ",\"element_bytes\":" << sizeof(BlockId)
            << ",\"index\":" << i << ",\"generation\":" << palette.generation
            << ",\"in_baseline\":" << boolean(palette.owner != PaletteOwner::Outside)
            << ",\"baseline_term\":\"" << OwnerName(palette.owner)
            << "\",\"seed_staging_index\":" << seed.staging_index
            << ",\"seed_staging_generation\":" << seed.staging_generation << '}';
      }
    out << "],\"baseline\":{\"published\":" << before.published.requested
        << ",\"awaiting\":" << before.awaiting.requested << ",\"returned\":" << before.returned.requested
        << ",\"synchronous_delivery\":" << before.synchronous_delivery.requested
        << ",\"packed_delivery\":" << before.packed_delivery.requested
        << ",\"gpu_pending\":" << before.gpu_pending.requested
        << ",\"capture_cache\":" << before.capture_cache.requested << "},\"worker\":{\"id\":" << before.worker
        << ",\"in_flight\":" << before.worker_in_flight << ",\"completed\":" << before.worker_completed
        << ",\"slots\":" << before.worker_slots.requested << ",\"ready\":" << before.worker_ready.requested
        << ",\"inactive\":" << before.worker_inactive.requested << ",\"task_bytes\":" << before.worker_task_bytes
        << ",\"task_allocator\":" << before.worker_task_allocator.requested
        << ",\"job_bytes\":" << before.worker_job_bytes << ",\"retry_bytes\":" << before.worker_retry_bytes
        << "},\"local_packet\":{\"present\":" << boolean(before.has_local_packet)
        << ",\"bytes\":" << before.local_packet.requested << ",\"in_baseline\":false,\"cross_owner\":"
        << before.local_cross_owner << ",\"cross_bytes\":" << before.local_cross_bytes
        << ",\"result_credit\":" << before.local_result_credit << ",\"gpu_credit\":" << before.local_gpu_credit
        << ",\"credit_bytes\":" << before.local_credit_bytes << "},\"temporary\":{\"upper\":" << upper
        << ",\"measured\":" << boolean(measured) << ",\"observed_peak\":";
    if (measured)
      out << row.stop.peak - row.start.live;
    else
      out << "null";
    out << ",\"refusals\":" << row.stop.refusals - row.start.refusals
        << ",\"max_request\":" << (measured ? row.stop.max_request : 0)
        << "},\"ticket\":{\"staging_index\":" << key.staging_index
        << ",\"staging_generation\":" << key.staging_generation
        << ",\"readback_index\":" << key.candidate.index
        << ",\"readback_generation\":" << key.candidate.generation
        << ",\"palette_id\":" << key.candidate.id << ",\"palette_bytes\":" << key.candidate.bytes
        << ",\"palette_capacity\":" << key.candidate.capacity
        << "},\"range\":{\"id\":" << after.range_id << ",\"bytes\":" << after.range.requested
        << ",\"capacity\":" << after.range_capacity << ",\"element_bytes\":" << sizeof(GpuBlockDrawRange)
        << ",\"in_baseline\":false,\"delivery_id\":" << row.delivery.range_id
        << ",\"delivery_bytes\":" << row.delivery.range.requested
        << ",\"delivery_baseline_term\":\"packed_delivery\",\"delivery_baseline_bytes\":"
        << row.delivery.packed_delivery.requested << ",\"delivery_palette_id\":" << row.delivery.candidate.id
        << ",\"delivery_palette_bytes\":" << row.delivery.candidate.bytes
        << ",\"published_id\":" << before.published_range_id
        << ",\"published_bytes\":" << before.published_range.requested << ",\"transfer\":";
    WriteTransfer(out, row);
    out << "}}";
    if (end_line)
      out << '\n';
  }

  static void End(void *context)
  {
    auto &self = *static_cast<Driver *>(context);
    Observe = nullptr;
    Context = nullptr;
    self.expect(self.used >= 2, "each job captures both a refused and a ready Finish");
    for (size_t i = 0; i < self.used; ++i)
    {
      self.Validate(self.witness[i]);
      self.Write(self.witness[i]);
    }
    if (self.fill_ring)
    {
      glFinish();
      for (auto &ticket : self.external)
      {
        self.expect(self.pipeline->OwnsReadbackSlot(ticket) && glIsSync(ticket.fence),
                    "each seeded external submission keeps its original driver fence");
        glDeleteSync(ticket.fence);
        self.pipeline->ReleaseReadbackSlot(ticket);
        self.expect(self.pipeline->GetAllocator().ReleaseStagingSlot(ticket.slotKey),
                    "each seeded external submission retires its exact staging key");
        ticket = {};
      }
      self.expect(LeaseCount(self.pipeline->InspectPackedHostPipeline()) == 0,
                  "the fixture releases all real ring leases");
    }
  }
};

template <class CacheAccess>
void Run(Check expect, UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
         RenderSettings settings, bool histogram, std::filesystem::path output_path = {})
{
  if (output_path.empty())
    output_path = histogram ? "packed-host-phase-histogram.jsonl" : "packed-host-phase-ordinary.jsonl";
  const auto parent = output_path.parent_path();
  std::error_code directory_error;
  if (!parent.empty())
    std::filesystem::create_directories(parent, directory_error);
  expect(!directory_error, "packed host phase output directory is available");

  std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
  expect(output.is_open(), "packed host phase fixture opens a dedicated JSONL receipt");
  Driver driver(output);
  const gpu_packed_async_range_fixture::PhaseControl control{
      &driver, &Driver::Begin, &Driver::SeedExisting, &Driver::CheckNinth, &Driver::End, true};
  gpu_packed_async_range_fixture::Run<CacheAccess>(expect, registry, definitions, settings,
                                                 histogram, &control);
  output.flush();
  expect(output.good(), "all packed host phase records were written to the dedicated JSONL receipt");
}
} // namespace cutum::gpu_packed_host_phase_fixture
