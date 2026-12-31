#include "Test/AsyncIoStorageFixture.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Memory/NameStorageSource.h"
#include "Core/Memory/RootStorageSource.h"
#include "Core/Memory/WindowsCrtFileTables.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/AsyncChunkIO.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/ChunkStorageService.h"
#include "World/IO/JsonChunkSerializer.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/Lighting/PersistedSectionLight.h"
#include "World/Lighting/SectionLightRestoreQueue.h"
#include "Diagnostics/MemoryAccounting/CatalogConstructionComposition.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cutum
{
struct AsyncIoStorageProbe
{
  struct WorkerTrace
  {
    std::mutex mutex;
    std::vector<AsyncIoWorkerSample> records = std::vector<AsyncIoWorkerSample>(96);
    std::array<const AsyncIoWorkerSample *, 8> parked{};
    size_t used{}, parked_count{};
    std::atomic<bool> released{false}, timed_out{false};
    std::atomic<bool> first_save_waiting{false}, resume_first_save{false};
    bool pause{false}, pause_index{false}, active_codecs{false}, overflow{false};
    std::atomic<bool> *cancel_on_decode{};

    static void Sample(void *context, const AsyncIoWorkerSample &sample) noexcept
    {
      auto &trace = *static_cast<WorkerTrace *>(context);
      if (trace.cancel_on_decode && sample.stage == AsyncIoWorkerStage::Decoded)
        trace.cancel_on_decode->store(true);
      bool park = trace.pause &&
          ((sample.kind == AsyncIoJobKind::Load && sample.stage == AsyncIoWorkerStage::Decoded) ||
           (sample.kind == AsyncIoJobKind::Flags && sample.stage == AsyncIoWorkerStage::Encoded) ||
           (trace.pause_index && sample.kind == AsyncIoJobKind::Warmup &&
            sample.stage == AsyncIoWorkerStage::Finished));
      const bool hold_writer = trace.active_codecs && sample.stage == AsyncIoWorkerStage::Codec &&
          sample.kind == AsyncIoJobKind::Save;
      const bool first_save = hold_writer && !trace.first_save_waiting.load();
      park |= trace.active_codecs && sample.stage == AsyncIoWorkerStage::Codec &&
          (sample.kind == AsyncIoJobKind::Load || sample.kind == AsyncIoJobKind::Flags || hold_writer) &&
          !first_save;
      {
        std::lock_guard lock(trace.mutex);
        if (trace.used == trace.records.size() ||
            (park && trace.parked_count == trace.parked.size()))
        {
          trace.overflow = true;
          return;
        }
        auto &record = trace.records[trace.used++];
        record = sample;
        if (park)
          trace.parked[trace.parked_count++] = &record;
      }
      if (first_save)
        trace.first_save_waiting.store(true);
      if (!park && !first_save)
        return;
      const auto deadline = Clock::now() + std::chrono::seconds(8);
      const auto can_continue = [&] { return trace.released.load() ||
          (first_save && trace.resume_first_save.load()); };
      while (!can_continue() && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (!can_continue())
        trace.timed_out.store(true);
    }

    const AsyncIoWorkerSample *Find(AsyncIoJobKind kind, AsyncIoWorkerStage stage,
                                    uint64_t key) const
    {
      for (size_t i = 0; i < used; ++i)
        if (records[i].kind == kind && records[i].stage == stage && records[i].key == key)
          return &records[i];
      return nullptr;
    }

    const IoCodecStorage *FindCodec(IoCodecKind kind, uint64_t key) const
    {
      for (size_t i = 0; i < used; ++i)
        if (records[i].codec.kind == kind && records[i].key == key)
          return &records[i].codec;
      return nullptr;
    }
  };

  using Clock = std::chrono::steady_clock;
  struct ReleaseWorkers
  {
    AllocatorSourcePhase &phase;
    WorkerTrace &trace;
    ~ReleaseWorkers()
    {
      phase.Close();
      trace.released.store(true);
    }
  };

  struct Gate
  {
    std::atomic<size_t> entered{0};
    std::atomic<bool> released{false};
    void Run()
    {
      ++entered;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      while (!released.load() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };

  struct Release
  {
    Gate &gate;
    ~Release() { gate.released.store(true); }
  };

  static void Require(bool condition, const char *message)
  {
    if (!condition)
      throw std::runtime_error(message);
  }

  static nlohmann::json CheckNativeStdio(const std::filesystem::path &root)
  {
#if defined(_WIN32) && defined(_MSC_VER) && defined(_M_X64)
    // Default buffering of a regular binary file in the pinned x64 UCRT.
    constexpr size_t buffer_bytes = 4096;
    using File = std::unique_ptr<FILE, decltype(&std::fclose)>;
    const auto path = root / "stdio.bin";
    const auto open = [&](const wchar_t *mode) {
      FILE *handle = nullptr;
      const auto error = _wfopen_s(&handle, path.c_str(), mode);
      File stream(handle, &std::fclose);
      Require(!error && stream, "open ordinary binary CRT stream");
      return stream;
    };
    const auto extent = [buffer_bytes](FILE *stream) -> size_t {
      char **base = nullptr, **next = nullptr;
      int *count = nullptr;
      Require(!_get_stream_buffer_pointers(stream, &base, &next, &count) &&
                  base && next && count && *count >= 0,
              "inspect CRT stream buffer state");
      if (!*base)
      {
        Require(!*next && !*count, "untouched CRT stream has no buffer");
        return 0;
      }
      const auto origin = reinterpret_cast<uintptr_t>(*base);
      const auto cursor = reinterpret_cast<uintptr_t>(*next);
      Require(cursor >= origin && cursor - origin <= buffer_bytes &&
                  static_cast<size_t>(*count) <= buffer_bytes - (cursor - origin),
              "CRT stream cursor and available bytes are within the default extent");
      return cursor - origin + static_cast<size_t>(*count);
    };
    auto writer = open(L"wb");
    const auto cold_write = extent(writer.get());
    Require(std::fputc('F', writer.get()) == 'F', "first CRT buffered write");
    const auto touched_write = extent(writer.get());
    const std::array<char, 2 * buffer_bytes - 1> payload{};
    Require(std::fwrite(payload.data(), 1, payload.size(), writer.get()) == payload.size(),
            "write more than one CRT buffer");
    Require(!std::fclose(writer.release()), "flush and close binary CRT writer");
    auto reader = open(L"rb");
    const auto cold_read = extent(reader.get());
    Require(std::fgetc(reader.get()) == 'F', "first CRT buffered read");
    const auto touched_read = extent(reader.get());
    Require(!std::fclose(reader.release()) && !cold_write && !cold_read &&
                touched_write == buffer_bytes && touched_read == buffer_bytes,
            "ordinary binary streams acquire the expected default CRT buffer on first use");
    const auto slot_limit = _getmaxstdio();
    Require(slot_limit > 0, "read current CRT stream slot limit");
    const auto file_tables = BoundWindowsCrtFileTables(slot_limit);
    return {{"supported", true}, {"cold_write", cold_write}, {"touched_write", touched_write},
            {"cold_read", cold_read}, {"touched_read", touched_read},
            {"file_slot_bytes_from_source", file_tables.fileSlotBytes}, {"slot_limit", slot_limit},
            {"file_table_profile_supported", file_tables.supported},
            {"crt_heap_total_observed", false}};
#else
    return {{"supported", false}};
#endif
  }

  static size_t Park(UAsyncChunkIO &io, Gate &gate, bool flags)
  {
    size_t count = 0;
    const auto park = [&](UJobThreadPool &pool) {
      for (size_t i = 0; i < pool.GetWorkerCount(); ++i)
        pool.Enqueue([&gate] { gate.Run(); });
      count += pool.GetWorkerCount();
    };
    park(io.LoadPool);
    if (io.BackgroundIoPool)
      park(*io.BackgroundIoPool);
    if (flags)
      park(io.ColumnLightFlagsPool);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (gate.entered.load() != count && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Require(gate.entered.load() == count, "I/O fixture workers did not reach the gate");
    return count;
  }

  static AsyncIoStorage Inspect(const UAsyncChunkIO &io)
  {
    std::array<AsyncIoStorageIdentity, 32> scratch{};
    return io.InspectRetainedIo(scratch.data(), scratch.size());
  }

  static nlohmann::json Describe(const AsyncIoStorage &s)
  {
    return {{"supported", s.supported}, {"retained_supported", s.retained_supported},
            {"queued", s.queued}, {"completed", s.completed}, {"active", s.active},
            {"callable", s.callable_bytes}, {"queued_backing", s.queued_backing},
            {"completed_backing", s.completed_backing}, {"shared_bytes", s.shared_bytes},
            {"shared_blocks", s.shared_blocks}, {"shared_aliases", s.shared_aliases},
            {"unknown_jobs", s.unknown_jobs}, {"warmup_keys", s.warmup_keys},
            {"warmup_requested", s.warmup_requested}};
  }

  static nlohmann::json Admission(const UAsyncChunkIO &io)
  {
    const auto source=io.ReadAdmissionSource();
    Require(source.Complete() && io.IsAdmissionSourceBound(source),"actual IO admission source bound to all four producers");
    return {{"covered",source.covered},{"limits",source.limits},{"admitted",source.admitted},
            {"completed",source.completed},{"total_limit",*source.TotalSlotsUpper()}};
  }

  static nlohmann::json CheckWorkerTrace(const WorkerTrace &trace)
  {
    using Kind = AsyncIoJobKind;
    using Stage = AsyncIoWorkerStage;
    std::array<size_t, static_cast<size_t>(Kind::Count)> entered{};
    for (size_t i = 0; i < trace.used; ++i)
    {
      const auto &sample = trace.records[i];
      Require(sample.sources.retained_supported, "actual worker storage profile supported at checkpoint");
      Require(sample.sources.registry_root.references == (sample.kind == Kind::Load) &&
                  sample.sources.storage_root.references ==
                      (sample.kind == Kind::Warmup || sample.kind == Kind::Cleanup),
              "actual worker references reflect the producer's captured roots");
      if (sample.stage == Stage::Entered)
        ++entered[static_cast<size_t>(sample.kind)];
    }
    Require(!trace.overflow && !trace.timed_out.load() &&
                entered == std::array<size_t, 6>{2, 1, 2, 1, 1, 2},
            "all six actual I/O producers run on their worker");
    auto *raw = trace.Find(Kind::Load, Stage::ReadBytes, 100);
    auto *decoded = trace.Find(Kind::Load, Stage::Decoded, 100);
    auto *read_publish = trace.Find(Kind::Load, Stage::BeforePublish, 100);
    Require(raw && decoded && read_publish && raw->input_bytes && !raw->decoded_bytes &&
                decoded->input_bytes == raw->input_bytes && decoded->decoded_bytes &&
                !read_publish->input_bytes && read_publish->decoded_bytes == decoded->decoded_bytes,
            "raw and decoded backing overlap before the raw input retires");
    auto *save = trace.Find(Kind::Save, Stage::Encoded, 200);
    auto *save_publish = trace.Find(Kind::Save, Stage::BeforePublish, 200);
    auto *flags_entered = trace.Find(Kind::Flags, Stage::Entered, 300);
    auto *flags_streaming = trace.Find(Kind::Flags, Stage::Codec, 300);
    auto *flags_encoded = trace.Find(Kind::Flags, Stage::Encoded, 300);
    Require(save && save->encoded_bytes && save->path_bytes && save_publish &&
                save_publish->encoded_bytes == save->encoded_bytes && flags_entered &&
                flags_streaming && flags_encoded && !flags_streaming->encoded_bytes &&
                !flags_encoded->encoded_bytes && flags_encoded->path_bytes &&
                flags_entered->sources.queued_backing > flags_streaming->sources.queued_backing &&
                flags_streaming->sources.queued_backing >=
                    flags_encoded->sources.queued_backing + 600 * sizeof(glm::ivec2),
            "the flag vector remains live during streaming and retires before replacement");
    const auto *index = trace.Find(Kind::Warmup, Stage::Finished, 0);
    const auto *directory = trace.Find(Kind::Warmup, Stage::Codec, 0);
    const auto *cleanup = trace.Find(Kind::Cleanup, Stage::Codec, 203);
    Require(directory && directory->codec.kind == IoCodecKind::DiskDirectoryEntry &&
                directory->codec.supported && directory->codec.scratch_bytes &&
                directory->codec.stack_buffer_bytes && !directory->sources.completed_backing &&
                index && index->disk_index.supported && index->disk_index.initialized == 1 &&
                index->disk_index.selected_initialized && index->disk_index.selected_columns >= 1 &&
                index->disk_index.selected_slices == index->disk_index.slices &&
                index->disk_index.slices >= 1 && !index->sources.completed_backing &&
                cleanup && cleanup->codec.kind == IoCodecKind::SliceCleanup &&
                cleanup->codec.supported && cleanup->codec.scratch_bytes &&
                cleanup->sources.completed_backing >= cleanup->codec.scratch_bytes &&
                trace.Find(Kind::Receipts, Stage::BeforePublish, 202) &&
                trace.Find(Kind::Cleanup, Stage::BeforePublish, 203) &&
                trace.Find(Kind::Cleanup, Stage::BeforePublish, 0),
            "index, receipts and both cleanup paths reach their worker terminal checkpoint");
    const auto *read_codec = trace.FindCodec(IoCodecKind::BinaryRead, 100);
    const auto *write_codec = trace.FindCodec(IoCodecKind::BinaryWrite, 200);
    const auto *receipt_encode = trace.FindCodec(IoCodecKind::ReceiptEncode, 201);
    const auto *receipt_write = trace.FindCodec(IoCodecKind::ReceiptWrite, 201);
    Require(read_codec && read_codec->input_bytes == raw->input_bytes &&
                !read_codec->scratch_bytes && read_codec->stack_buffer_bytes == CHUNK_VOLUME &&
                read_codec->output_bytes + sizeof(UChunkBuffer) == decoded->decoded_bytes &&
                write_codec && !write_codec->scratch_bytes &&
                write_codec->stack_buffer_bytes == (3 * CHUNK_VOLUME + 2) * sizeof(uint16_t) &&
                write_codec->output_bytes == save->encoded_bytes &&
                flags_streaming->codec.kind == IoCodecKind::FlagsWrite &&
                !flags_streaming->codec.output_bytes && !flags_encoded->codec.output_bytes &&
                flags_streaming->codec.stack_buffer_bytes == 32 &&
                !flags_encoded->codec.stack_buffer_bytes &&
                receipt_encode && !receipt_encode->scratch_bytes && receipt_encode->output_bytes &&
                receipt_encode->stack_buffer_bytes == persisted_light_detail::kReceiptEncodingBufferBytes &&
                receipt_write && receipt_write->output_bytes == receipt_encode->output_bytes,
            "binary, receipt and flags codec storage joins the actual worker");
    return {{"entered", entered}, {"read_input", raw->input_bytes},
            {"decoded_backing", decoded->decoded_bytes}, {"binary_encoded", save->encoded_bytes},
            {"flags_encoded", flags_encoded->encoded_bytes}, {"samples", trace.used},
            {"binary_read_scratch", read_codec->scratch_bytes},
            {"binary_read_inline_light", read_codec->stack_buffer_bytes},
            {"binary_write_scratch", write_codec->scratch_bytes},
            {"binary_write_stack_buffer", write_codec->stack_buffer_bytes},
            {"binary_write_shared_bytes", save->sources.shared_bytes},
            {"flags_dom", 0}, {"flags_row_buffer", flags_streaming->codec.stack_buffer_bytes},
            {"flags_signature_heap", flags_streaming->codec.scratch_bytes},
            {"flags_snapshot_retired_before_replace", true},
            {"receipt_write_dom", receipt_encode->scratch_bytes},
            {"receipt_encode_buffer", receipt_encode->stack_buffer_bytes},
            {"receipt_write_output", receipt_write->output_bytes},
            {"disk_index_slices", index->disk_index.slices},
            {"directory_sampled", directory->codec.scratch_bytes},
            {"directory_inline", directory->codec.stack_buffer_bytes},
            {"disk_index_requested", index->disk_index.requested}};
  }

  static nlohmann::json CheckLoadCredits(const std::string &folder, glm::ivec3 coord,
                                        UChunkStorageService &storage, UBlockRegistry &registry)
  {
    constexpr auto cap = UAsyncChunkIO::kMaxOutstandingLoads;
    Gate gate;
    UAsyncChunkIO io;
    Release resume{gate};
    const auto cold_slots = Inspect(io).completed_slots_bytes;
    Park(io, gate, false);
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    const glm::ivec3 absent(coord.x, coord.y + 300, coord.z);
    const auto request = [&](glm::ivec3 slice, uint64_t demand) {
      return io.RequestLoad(slice, storage, registry, folder, {coord, 2}, cancelled, demand);
    };
    Require(request(coord, 1), "real queued reader reserves one credit");
    const auto queued_path_backing = Inspect(io).queued_backing;
    for (size_t i = 1; i < cap; ++i)
      Require(request(absent, 1 + i), "absent result fills an admitted slot");
    Require(io.GetOutstandingLoadCount() == cap && io.GetLoadResultQueueDepth() == cap - 1 &&
                !request(coord, cap + 1), "queued and ready readers share the same limit");
    const auto full_source=Admission(io);
    gate.released.store(true);
    Require(io.WaitIdleFor(std::chrono::seconds(5)), "queued reader drains before deadline");
    const auto full_slots = Inspect(io).completed_slots_bytes;
    Require(cold_slots == full_slots && full_slots[0] > 0 && full_slots[1] > 0 && full_slots[2] > 0,
            "the first and full completion cohorts use the admission-sized reserve");
    auto returned = io.DrainLoads();
    StlSourceStorage delivered_slots;
    delivered_slots.Buffer(returned.capacity(), sizeof(AsyncChunkLoadResult));
    Require(returned.size() == cap && returned.back().success && io.GetOutstandingLoadCount() == cap &&
                delivered_slots.bytes.requested == full_slots[0] && !request(coord, cap + 1),
            "drained results retain their credits and a separate delivery vector");
    const auto returned_source=Admission(io);
    returned.pop_back();
    Require(request(coord, cap + 1) && io.WaitIdleFor(std::chrono::seconds(5)) &&
                io.GetOutstandingLoadCount() == cap, "one released result admits exactly one successor");
    auto held = std::move(returned.back());
    returned.pop_back();
    io.RequeueLoads(returned.data(), returned.size());
    cancelled->store(true);
    io.NoteLoadCancellation();
    Require(io.DiscardCancelledLoads() == cap - 1 && io.GetOutstandingLoadCount() == 1,
            "cancellation releases ready results while the escaped load stays charged");
    const auto escaped_source=Admission(io);
    const auto after_cancel_slots = Inspect(io).completed_slots_bytes;
    Require(after_cancel_slots == cold_slots,
            "cancellation retains the prepared ring while the delivery vector is alive");
    const auto held_demand = held.demandId;
    held = {};
    Require(io.GetOutstandingLoadCount() == 0, "last returned result releases the last load credit");
    return {{"status", "PASS"}, {"limit", cap}, {"queued_while_full", 1},
            {"source_full",full_source},{"source_returned",returned_source},
            {"source_escaped",escaped_source},{"source_retired",Admission(io)},
            {"ready_while_full", cap - 1}, {"escaped_demand", held_demand}, {"outstanding_after", 0},
            {"queued_path_backing", queued_path_backing}, {"cold_slot_requests", cold_slots},
            {"full_slot_requests", full_slots}, {"after_cancel_slot_requests", after_cancel_slots},
            {"returned_slot_request", delivered_slots.bytes.requested},
            {"load_record_width", sizeof(AsyncChunkLoadResult)}};
  }

  static nlohmann::json CheckBinaryReadEnvelope(const std::filesystem::path &root, UBlockRegistry &registry)
  {
    using Kind = AsyncIoJobKind;
    using Stage = AsyncIoWorkerStage;
    constexpr auto limit = UBinaryChunkSerializer::kMaxFrameBytes;
    const auto raw_request_max = limit + NameStorageAlignmentSlack(limit);
    const glm::ivec3 coord(1, -2, 2);
    const glm::ivec3 first = coord * CHUNK_SIZE;
    UChunk chunk(coord);
    for (int n = 0; n < CHUNK_VOLUME; ++n)
    {
      const glm::ivec3 cell(n % CHUNK_SIZE, n / CHUNK_SIZE % CHUNK_SIZE,
                            n / (CHUNK_SIZE * CHUNK_SIZE));
      chunk.SetBlockLocal(cell, static_cast<BlockId>(n + 8));
      chunk.SetFluidLocal(cell, FluidCellState::Source());
    }
    std::array<uint8_t, CHUNK_VOLUME> light{};
    light.fill(91);
    chunk.ReplaceLightData(light);
    chunk.SetWeatherState(0.5f, 12.25);

    UChunkStorageService storage;
    auto maximum = storage.SerializeChunk(coord, chunk, registry).bytes;
    const auto authored_bytes = maximum.size();
    constexpr size_t palette_start = 19;
    constexpr size_t authored_palette = CHUNK_VOLUME + 1;
    constexpr size_t maximum_palette = std::numeric_limits<uint16_t>::max();
    maximum.insert(maximum.begin() + palette_start + authored_palette * 2,
                   (maximum_palette - authored_palette) * 2, 0);
    maximum[17] = maximum[18] = 255;
    Require(maximum.size() == limit, "authored maximum has a complete 16-bit palette and one run per cell");
    const auto folder = root.string();
    const auto path = storage.ChunkFilePath(folder, coord, ChunkDiskFormat::Binary);
    AllocatorSourcePhase phase(NewRootStorageEpoch(), 1);
    WorkerTrace trace;
    const AsyncIoWorkerProbe probe{phase, &trace, WorkerTrace::Sample};
    UAsyncChunkIO io;
    io.WorkerProbe = &probe;
    const auto load = [&](uint64_t demand) {
      Require(io.RequestLoad(coord, storage, registry, folder, {coord, 1}, {}, demand) &&
                  io.WaitIdleFor(std::chrono::seconds(5)), "the disk load completes on its actual worker");
      auto ready = io.DrainLoads();
      Require(ready.size() == 1 && !ready.front().payload.capacity(),
              "a ready result does not own the file bytes");
      return ready;
    };
    constexpr std::array<size_t, 4> removed_bytes{
        2 * (4 + CHUNK_VOLUME) + 10, 4 + CHUNK_VOLUME + 10, 10, 0};
    nlohmann::json versions = nlohmann::json::array();
    size_t max_decoded = 0;
    size_t max_decoding = 0;
    for (size_t i = 0; i < removed_bytes.size(); ++i)
    {
      const auto version = static_cast<uint8_t>(i + 1);
      auto bytes = std::vector<uint8_t>(maximum.begin(), maximum.end() - removed_bytes[i]);
      bytes[4] = version;
      Require(storage.WriteBytesAtomically(path, bytes), "write an actual compatible frame");
      const auto ready = load(version);
      const auto &result = ready.front();
      const auto *raw = trace.Find(Kind::Load, Stage::ReadBytes, version);
      const auto *decoded = trace.Find(Kind::Load, Stage::Decoded, version);
      const auto *published = trace.Find(Kind::Load, Stage::BeforePublish, version);
      const auto *codec = trace.FindCodec(IoCodecKind::BinaryRead, version);
      Require(result.success && result.decodedBuffer && result.decodedBuffer->HasDecodedTerrainFrame(coord) &&
                  result.decodedBuffer->GetBlock(first) == 8 &&
                  result.decodedBuffer->GetBlock(first + glm::ivec3(CHUNK_SIZE - 1)) == CHUNK_VOLUME + 7 &&
                  (version < 2 || result.decodedBuffer->GetFluidPacked(first) == PackFluidCellState(FluidCellState::Source())) &&
                  (version < 3 || result.decodedBuffer->GetLightPacked(first) == 91),
              "all historical versions retain their expected terrain fields");
      Require(raw && decoded && published && codec &&
                  raw->input_bytes == bytes.size() + NameStorageAlignmentSlack(bytes.size()) &&
                  !raw->decoded_bytes && decoded->input_bytes == raw->input_bytes &&
                  !codec->scratch_bytes && codec->stack_buffer_bytes == (version >= 3 ? CHUNK_VOLUME : 0) &&
                  !published->input_bytes && published->decoded_bytes == decoded->decoded_bytes,
              "a worker decodes the input in place and retires it before publication");
      const auto requests = result.decodedBuffer->GetAllocationSnapshot();
      max_decoded = std::max(max_decoded, published->decoded_bytes);
      max_decoding = std::max(max_decoding, published->decoded_bytes - requests.live_bytes + requests.peak_bytes);
      versions.push_back({{"version", version}, {"file_bytes", bytes.size()}, {"raw_request_bytes", raw->input_bytes},
          {"decoded_ready_bytes", published->decoded_bytes}, {"decoder_table_peak", requests.peak_bytes}});
    }
    UBlockWorld cold;
    Require(storage.LoadChunk(coord, cold, folder, registry) == CHUNK_VOLUME && cold.GetBlock(first) == 8,
            "the same maximum frame is accepted by the synchronous storage route");
    auto oversized = maximum;
    oversized.push_back(0);
    Require(storage.WriteBytesAtomically(path, oversized), "write an overlong test frame");
    {
      const auto rejected = load(5);
      const auto *raw = trace.Find(Kind::Load, Stage::ReadBytes, 5);
      Require(!rejected.front().success && !rejected.front().decodedBuffer && raw && !raw->input_bytes &&
                  !trace.Find(Kind::Load, Stage::Decoded, 5) &&
                  storage.LoadChunk(coord, cold, folder, registry) < 0 &&
                  cold.GetChunkManager().HasUnresolvedTerrainColumnRead(coord) && cold.GetBlock(first) == 8,
              "both routes refuse an overlong file and keep existing terrain protected");
    }
    Require(storage.WriteBytesAtomically(path, maximum), "restore the valid test frame");
    {
      const auto recovered = load(6);
      Require(recovered.front().success && recovered.front().decodedBuffer &&
                  recovered.front().decodedBuffer->HasDecodedTerrainFrame(coord),
              "a subsequent valid read recovers after the test refusal");
    }
    const auto workers = io.GetLoadWorkerCount();
    const auto slots = UAsyncChunkIO::kMaxOutstandingLoads;
    Require(!trace.overflow && io.GetOutstandingLoadCount() == 0, "all binary read results release their slots");
    return {{"status", "PASS"}, {"compatible", versions}, {"frame_limit", limit}, {"authored_bytes", authored_bytes},
            {"oversize_rejected", true}, {"valid_retry", true}, {"heap_palette_bytes", 0},
            {"raw_request_max", raw_request_max}, {"ready_backing_max", max_decoded},
            {"active_decoded_peak", max_decoding}, {"worker_limit", workers},
            {"binary_read_payload_upper", slots * max_decoded + workers * (raw_request_max + max_decoding - max_decoded)},
            {"outstanding_after", io.GetOutstandingLoadCount()}};
  }

  static nlohmann::json CheckIndexWarmup(const std::filesystem::path &root, UBlockRegistry &registry)
  {
    constexpr auto cap = UChunkStorageService::kMaxCachedDiskIndexes;
    UChunkStorageService storage;
    Gate gate;
    UAsyncChunkIO io;
    Release resume{gate};
    Park(io, gate, true);
    const auto folder = [&](size_t n) { return (root / std::to_string(n)).string(); };
    const glm::ivec3 column(-1, 0, 2);
    const auto save = [&](size_t n, int y) {
      const glm::ivec3 coord(column.x, y, column.z);
      UChunk slice(coord);
      Require(storage.SaveChunk(coord, slice, folder(n), registry), "write a real indexed terrain frame");
    };
    save(0, -4);
    Require(io.RequestDiskIndexWarmup(storage, folder(0)) &&
                !io.RequestDiskIndexWarmup(storage, folder(1)) &&
                io.GetOutstandingIndexWarmupCount() == 1,
            "only one blocked index warmup can own a path");
    const auto full_source=Admission(io);
    io.CancelPending();
    const auto cancelled_source=Admission(io);
    Require(io.GetOutstandingIndexWarmupCount() == 0 && storage.InspectDiskIndexStorage().folders == 0 &&
                io.RequestDiskIndexWarmup(storage, folder(0)),
            "cancelling a queued warmup releases its path and permits retry");
    gate.released.store(true);
    Require(io.WaitIdleFor(std::chrono::seconds(5)) && io.GetOutstandingIndexWarmupCount() == 0 &&
                storage.InspectDiskIndexStorage().folders == 1,
            "completed warmup retains only its cached index");
    for (size_t n = 1; n <= cap; ++n)
    {
      save(n, -4);
      Require(io.RequestDiskIndexWarmup(storage, folder(n)) && io.WaitIdleFor(std::chrono::seconds(5)) &&
                  storage.InspectDiskIndexStorage().folders == std::min(cap, n + 1),
              "each warmup respects the bounded folder index cache");
    }
    save(0, -2);
    {
      UChunkStorageService legacy({ChunkWriteFormat::Json, false});
      const glm::ivec3 coord{column.x, -4, column.z};
      const UChunk slice(coord);
      Require(legacy.SaveChunk(coord, slice, folder(0), registry),
              "retain the real legacy representation of an indexed slice");
    }
    Require(storage.InspectDiskIndexStorage().slices == cap &&
                storage.GetHighestChunkSliceOnDisk(folder(0), column) == -2 &&
                !storage.IsChunkSliceAbsentOnDisk(folder(0), {column.x, -4, column.z}) &&
                storage.InspectDiskIndexStorage().folders == cap,
            "late write to an evicted folder rebuilds its index from both saved slices");
    const auto joined = storage.InspectDiskIndexStorage();
    Require(joined.tables == 1 + 2 * cap && joined.slices == cap + 1 &&
                joined.slice_slots == cap + 1 && joined.slice_requested == (cap + 1) * sizeof(int),
            "both disk formats share one compact indexed coordinate");
    Require(storage.RemoveChunkSliceFromDisk(folder(0), {column.x, -2, column.z}) &&
                storage.GetHighestChunkSliceOnDisk(folder(0), column) == -4 &&
                storage.IsChunkSliceAbsentOnDisk(folder(0), {column.x, -2, column.z}),
            "removal invalidates the reconstructed index");
    return {{"status", "PASS"}, {"folder_limit", cap}, {"visited_folders", cap + 1},
            {"source_full",full_source},{"source_cancelled",cancelled_source},{"source_retired",Admission(io)},
            {"cancelled_retry", true}, {"evicted_folder_rebuilt", true},
            {"outstanding_after", io.GetOutstandingIndexWarmupCount()}, {"packed_tables", joined.tables},
            {"packed_slices", joined.slices}, {"packed_slice_bytes", joined.slice_requested}};
  }

  static nlohmann::json CheckDiskIndexHistory(const std::filesystem::path &root)
  {
    constexpr auto limit = UChunkStorageService::kMaxDirtyDiskColumns;
    constexpr auto columns = limit + 64;
    const auto folder = root.string();
    const auto chunks = root / "chunks";
    std::filesystem::create_directories(chunks);
    UChunkStorageService storage;
    const auto slice = [](size_t n) { return glm::ivec3(100 + static_cast<int>(n), -2, -4); };
    const auto write = [](const std::filesystem::path &path) {
      std::ofstream file(path);
      file.put('0');
      file.close();
      Require(file.good(), "write an indexed physical filename");
    };
    const auto write_canonical = [&](glm::ivec3 coord) {
      write(storage.ChunkFilePath(folder, coord, ChunkDiskFormat::Binary));
    };
    for (size_t n = 0; n < columns; ++n)
      write_canonical(slice(n));
    const glm::ivec3 alias(6, -3, 2);
    write_canonical(alias);
    write(chunks / "+06_-3_ 02.json");
    storage.PrepareHighestChunkSliceIndex(folder);
    const auto warm = storage.InspectDiskIndexStorage();
    for (int n = 0; n < 16; ++n)
      Require(storage.RemoveChunkSliceFromDisk(folder, {-10 - n, -2, -4}), "remove an absent slice");
    const auto absent = storage.InspectDiskIndexStorage();
    Require(absent.dirty == 0 && absent.requested == warm.requested,
            "absent cleanup adds no indexed history");
    const glm::ivec3 delayed(-40, -2, -4);
    write_canonical(delayed);
    Require(storage.RemoveChunkSliceFromDisk(folder, delayed), "remove a file before its save acknowledgement");
    storage.RecordChunkSliceSaved(folder, delayed);
    Require(storage.InspectDiskIndexStorage().requested == warm.requested &&
                storage.IsChunkSliceAbsentOnDisk(folder, delayed),
            "a late save acknowledgement cannot put a removed slice back into the index");
    Require(storage.RemoveChunkSliceFromDisk(folder, alias) &&
                storage.GetHighestChunkSliceOnDisk(folder, alias) == alias.y &&
                !storage.IsChunkSliceAbsentOnDisk(folder, alias) &&
                !storage.ReadKnownAbsentTerrainSlice(folder, alias),
            "dirty refresh keeps an existing alias with noncanonical signed horizontal fields");

    for (size_t n = 0; n < limit; ++n)
      Require(storage.RemoveChunkSliceFromDisk(folder, slice(n)), "build bounded removal history");
    auto successor = slice(0);
    successor.y = 3;
    write_canonical(successor);
    storage.RecordChunkSliceSaved(folder, successor);
    const auto dirty = storage.InspectDiskIndexStorage();
    Require(dirty.dirty == limit && dirty.dirty_slice_slots == limit && dirty.folders == 1,
            "a committed replacement leaves the old dirty backing charge exact");
    Require(storage.RemoveChunkSliceFromDisk(folder, slice(limit)) && storage.InspectDiskIndexStorage().folders == 0,
            "the next dirty column retires the folder cache");
    Require(storage.GetHighestChunkSliceOnDisk(folder, slice(1)) == kNoChunkSliceOnDisk &&
                storage.GetHighestChunkSliceOnDisk(folder, successor) == successor.y &&
                storage.GetHighestChunkSliceOnDisk(folder, alias) == alias.y &&
                !storage.IsChunkSliceAbsentOnDisk(folder, slice(columns - 1)),
            "rebuild recovers saved, missing and legacy slices exactly");
    const auto rebuilt = storage.InspectDiskIndexStorage();
    for (size_t n = limit + 1; n < columns - 1; ++n)
    {
      const auto coord = slice(n);
      Require(storage.RemoveChunkSliceFromDisk(folder, coord) && storage.IsChunkSliceAbsentOnDisk(folder, coord),
              "consume a removal and release its slice backing");
    }
    const auto compacted = storage.InspectDiskIndexStorage();
    Require(compacted.folders == 1 && compacted.columns == 3 && compacted.dirty == 0 &&
                compacted.dirty_slice_slots == 0 && compacted.bucket_slots < rebuilt.bucket_slots &&
                compacted.requested < rebuilt.requested &&
                !storage.IsChunkSliceAbsentOnDisk(folder, successor) && !storage.IsChunkSliceAbsentOnDisk(folder, alias),
            "bucket compaction releases history while leaving live rows usable");
    return {{"status", "PASS"}, {"absent_cleanup_requests", absent.requested - warm.requested},
            {"dirty_column_limit", limit}, {"dirty_slice_slot_limit", UChunkStorageService::kMaxDirtyDiskSliceSlots},
            {"observed_dirty_slots", dirty.dirty_slice_slots}, {"eviction_reloads_committed_successor", true},
            {"noncanonical_alias_visible", true}, {"delayed_save_ack_ignored", true},
            {"rebuilt_requests", rebuilt.requested},
            {"compacted_requests", compacted.requested}, {"rebuilt_buckets", rebuilt.bucket_slots},
            {"compacted_buckets", compacted.bucket_slots}, {"live_after_compaction", compacted.columns}};
  }

  static nlohmann::json CheckJoinedExecution(const std::string &folder, const glm::ivec3 &coord,
                                             UChunkStorageService &storage, UBlockRegistry &registry)
  {
    using Stage = AsyncIoWorkerStage;
    const auto load_workers = UAsyncChunkIO::LoadWorkerBudget();
    const auto participants = load_workers + 1 + UAsyncChunkIO::HasBackgroundIoBudget();
    AllocatorSourcePhase phase(NewRootStorageEpoch(), participants);
    WorkerTrace trace;
    trace.pause = true;
    trace.pause_index = UAsyncChunkIO::HasBackgroundIoBudget();
    const AsyncIoWorkerProbe probe{phase, &trace, WorkerTrace::Sample};
    UAsyncChunkIO io;
    ReleaseWorkers release{phase, trace};
    auto cancellation = std::make_shared<std::atomic<bool>>(false);
    std::weak_ptr<std::atomic<bool>> weak = cancellation;
    const ChunkGenerationToken token{{coord.x, 0, coord.z}, 2};
    const glm::ivec3 absent(coord.x, coord.y + 300, coord.z);
    Require(io.RequestLoad(coord, storage, registry, folder, token, cancellation, 580) &&
                io.RequestRemoveChunkSlices({8, 0, 0}, 0, 0, storage, folder, 581) &&
                io.WaitIdleFor(std::chrono::seconds(6)), "prepare real delivered I/O owners");
    auto held_reads = io.DrainLoads();
    auto held_saves = io.DrainSaves();
    Require(held_reads.size() == 1 && held_reads.front().decodedBuffer &&
                held_saves.size() == 1 && held_saves.front().success,
            "one delivered decoded read and one delivered write ACK stay live");
    const AsyncIoReturnedBatches held{&held_reads, &held_saves, nullptr};
    io.WorkerProbe = &probe;
    Require(io.RequestLoad(absent, storage, registry, folder, token, cancellation, 590),
            "one absent result remains in the completion ring");
    // One extra read remains pending while every load worker holds the same
    // cancellation control. This crosses the actual pool ownership boundary.
    for (size_t i = 0; i <= load_workers; ++i)
      Require(io.RequestLoad(coord, storage, registry, folder, token, cancellation, 600 + i),
              "admit one real read for each worker and a queued successor");
    io.RequestSaveColumnLightFlags(folder, 700, {{0, 0}}, "join-execution");
    io.RequestDiskIndexWarmup(storage, folder);
    io.RequestRemoveChunkSlices({8, 0, 0}, 0, 0, storage, folder, 701);
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    for (;;)
    {
      {
        std::lock_guard lock(trace.mutex);
        if (trace.parked_count == participants)
          break;
      }
      Require(Clock::now() < deadline, "I/O execution participants park before the deadline");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::array<AsyncIoStorageIdentity, 32> queue_shared{}, scratch{};
    const auto queues = io.InspectRetainedIo(queue_shared.data(), queue_shared.size(), &phase, &held, 1);
    const auto roots = io.InspectBorrowedIoRoots(phase, storage, registry);
    const auto join = [&](const AllocatorSourcePhase &source_phase, const auto &list, size_t count) {
      return JoinAsyncIoWorkers(source_phase, roots, queues, queue_shared.data(), queues.shared_blocks,
                                list.data(), count, scratch.data(), scratch.size());
    };
    const auto joined = join(phase, trace.parked, participants);
    const auto warmup_active = size_t(UAsyncChunkIO::HasBackgroundIoBudget());
    Require(queues.retained_supported && queues.active == participants &&
                queues.queued[0] == 1 && queues.shared_blocks == 11 - warmup_active &&
                queues.completed == std::array<size_t, 3>{1, 0, 0} &&
                queues.returned == std::array<size_t, 3>{1, 1, 0} &&
                joined.supported && joined.participants == participants &&
                joined.shared_blocks == 12 + load_workers &&
                joined.shared_aliases == 2 * load_workers + 1 + warmup_active &&
                joined.shared_bytes > queues.shared_bytes && joined.local_backing &&
                joined.registry_references == load_workers + 1 && joined.storage_references == 2 &&
                joined.disk_index_requested == roots.disk_index.requested && joined.disk_index_requested &&
                joined.admitted_slots == std::array<size_t, kAsyncIoCreditKinds>{load_workers + 3, 2, 1, 1} &&
                joined.queue_slots && joined.completion_slots && joined.returned_slots && joined.returned_backing,
            "pending, active, ready and delivered allocations share controls and account every admitted slot");
    const auto missing_delivery = io.InspectRetainedIo(scratch.data(), scratch.size(), &phase);
    std::array<AsyncIoStorageIdentity, 32> alternate_union{};
    Require(missing_delivery.retained_supported &&
                !JoinAsyncIoWorkers(phase, roots, missing_delivery, scratch.data(), missing_delivery.shared_blocks,
                                    trace.parked.data(), participants, alternate_union.data(), alternate_union.size()).supported,
            "omitting a delivered read and ACK leaves unmatched admission credits");
    {
      UAsyncChunkIO foreign_io;
      Require(foreign_io.RequestLoad(absent, storage, registry, folder, token, {}, 591),
              "produce a delivery with a different admission counter");
      const auto foreign_reads = foreign_io.DrainLoads();
      const AsyncIoReturnedBatches foreign_batches{&foreign_reads, &held_saves, nullptr};
      const auto foreign = io.InspectRetainedIo(scratch.data(), scratch.size(), &phase, &foreign_batches, 1);
      Require(!foreign.retained_supported, "an I/O instance cannot claim a foreign delivery credit");
    }

    CatalogResourceRoots catalog_roots;
    catalog_roots.registry = &registry;
    const auto registry_storage = MeasureCatalogStorage(nullptr, 0, nullptr, 0, {}, catalog_roots);
    const auto catalog = BoundRetainedCatalogRequests(registry_storage);
    NameStorageEnvelope composed{joined.requested, joined.supported && catalog.supported, catalog.overflow};
    NameStorageAdd(composed, catalog.requested_heap_upper);
    Require(composed.supported && !composed.overflow && catalog.requested_heap_upper > 0 &&
                roots.registry == reinterpret_cast<uintptr_t>(catalog_roots.registry) &&
                registry_storage.Objects(CatalogObjectKind::Registry) == 1,
            "add the same retained registry graph once across all worker references");
    const auto join_roots = [&](const AsyncIoRootBinding &binding) {
      return JoinAsyncIoWorkers(phase, binding, queues, queue_shared.data(), queues.shared_blocks,
                                trace.parked.data(), participants, scratch.data(), scratch.size());
    };
    UBlockRegistry other_registry(nullptr);
    UChunkStorageService other_storage;
    Require(!join_roots({}).supported &&
                !join_roots(io.InspectBorrowedIoRoots(phase, other_storage, registry)).supported &&
                !join_roots(io.InspectBorrowedIoRoots(phase, storage, other_registry)).supported,
            "missing and foreign world roots reject");
    auto wrong_lifetime = roots;
    wrong_lifetime.registry_lifetime = reinterpret_cast<uintptr_t>(other_registry.GetLifetimeIdentity().get());
    Require(!join_roots(wrong_lifetime).supported, "a registry generation mismatch rejects");
    Require(!join(phase, trace.parked, participants - 1).supported, "missing worker rejects");
    auto altered = trace.parked;
    altered[0] = altered[1];
    Require(!join(phase, altered, participants).supported, "duplicate worker rejects");
    const auto end = trace.parked.begin() + participants;
    const auto load = std::find_if(trace.parked.begin(), end, [](const auto *sample) {
      return sample->kind == AsyncIoJobKind::Load;
    });
    Require(load != end && (*load)->sources.shared_blocks == 3, "load supplies cancellation, credit and counter");
    auto conflict = **load;
    auto conflict_list = trace.parked;
    for (size_t i = 0; i < participants; ++i)
      if (conflict_list[i]->job == conflict.job)
        conflict_list[i] = &conflict;
    ++conflict.shared[0].backing;
    ++conflict.sources.shared_bytes;
    Require(!join(phase, conflict_list, participants).supported, "shared size disagreement rejects");
    AllocatorSourcePhase foreign(NewRootStorageEpoch(), participants);
    Require(!join(foreign, trace.parked, participants).supported, "foreign phase epoch rejects");
    phase.Close();
    Require(!join(phase, trace.parked, participants).supported, "closed phase rejects");
    trace.released.store(true);
    cancellation.reset();
    Require(io.WaitIdleFor(std::chrono::seconds(6)) &&
                io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(6)) &&
                !trace.timed_out.load(), "coherent I/O execution completes before deadline");
    const auto completed = Inspect(io);
    Require(completed.supported && completed.completed[0] == load_workers + 2 &&
                completed.completed[1] == 1 && completed.completed[2] == 1 &&
                completed.shared_bytes < joined.shared_bytes && completed.shared_blocks + 3 == joined.shared_blocks &&
                !completed.storage_root.references && !completed.registry_root.references,
            "the same cancellation control survives queue publication");
    {
      const auto reads = io.DrainLoads();
      Require(!weak.expired() && Inspect(io).shared_blocks == 6 &&
                  io.GetOutstandingLoadCount() == reads.size() + held_reads.size(),
              "returned owners leave the queue census and keep their admission credits");
    }
    held_reads.clear();
    held_saves.clear();
    Require(weak.expired(), "all joined source owners retire");
    auto flags = io.DrainColumnLightFlagsSaves();
    AllocatorSourcePhase idle(NewRootStorageEpoch(), 0);
    // Empty vectors still have capacity. The sole live flag result owns its
    // credit even after every I/O worker has retired from the sampled phase.
    const AsyncIoReturnedBatches idle_batches{&held_reads, &held_saves, &flags};
    const auto idle_sources = io.InspectRetainedIo(queue_shared.data(), queue_shared.size(), &idle, &idle_batches, 1);
    const auto idle_join = JoinAsyncIoWorkers(idle, io.InspectBorrowedIoRoots(idle, storage, registry),
        idle_sources, queue_shared.data(), idle_sources.shared_blocks, nullptr, 0, scratch.data(), scratch.size());
    Require(idle_join.supported && idle_join.admitted_slots == std::array<size_t, kAsyncIoCreditKinds>{0, 1, 1, 0} &&
                idle_join.returned_slots == joined.returned_slots + sizeof(AsyncColumnLightFlagsSaveResult) &&
                idle_sources.returned == std::array<size_t, 3>{0, 0, 1} && idle_join.returned_backing,
            "idle join retains delivered vector capacity and the remaining write and flag credits");
    idle.Close();
    return {{"participants", participants}, {"shared_bytes", joined.shared_bytes},
            {"shared_aliases", joined.shared_aliases}, {"callable_bytes", joined.callable_bytes},
            {"registry_references", joined.registry_references}, {"storage_references", joined.storage_references},
            {"disk_index_requested", joined.disk_index_requested}, {"foreign_root_controls", true},
            {"background_participated", trace.pause_index},
            {"local_backing", joined.local_backing}, {"negative_controls", true},
            {"captured_backing", joined.captured_backing}, {"queue_slots", joined.queue_slots},
            {"completion_slots", joined.completion_slots}, {"returned_slots", joined.returned_slots},
            {"returned_backing", joined.returned_backing}, {"io_requested", joined.requested},
            {"admitted_slots", joined.admitted_slots}, {"registry_upper", catalog.requested_heap_upper},
            {"registry_merge_roots", registry_storage.Objects(CatalogObjectKind::Merge)},
            {"registry_placeholder_roots", registry_storage.Objects(CatalogObjectKind::Placeholder)},
            {"combined_upper", composed.requested}, {"idle_delivery_slots", idle_join.returned_slots},
            {"missing_and_foreign_delivery_rejected", true}};
  }

  static nlohmann::json CheckActiveCodecs(const std::string &folder, const glm::ivec3 &read_coord,
                                         const glm::ivec3 &save_column, UChunkStorageService &storage,
                                         UBlockWorld &world, UBlockRegistry &registry, bool share_pool, bool observe_delivery = false)
  {
    const bool dedicated_writer = !share_pool && UAsyncChunkIO::HasBackgroundIoBudget();
    const auto reads = UAsyncChunkIO::LoadWorkerBudget() - !dedicated_writer;
    const auto participants = reads + 2;
    AllocatorSourcePhase phase(NewRootStorageEpoch(), participants);
    WorkerTrace trace;
    trace.active_codecs = true;
    const AsyncIoWorkerProbe probe{phase, &trace, WorkerTrace::Sample};
    UAsyncChunkIO io;
    if (share_pool)
      io.BackgroundIoPool.reset();
    ReleaseWorkers release{phase, trace};
    io.WorkerProbe = &probe;

    world.SetBlock(save_column * CHUNK_SIZE + glm::ivec3(1, CHUNK_SIZE + 1, 1), 8);
    const ChunkGenerationToken token{{read_coord.x, 0, read_coord.z}, 2};
    const auto wait_for = [&](auto condition) {
      const auto deadline = Clock::now() + std::chrono::seconds(5);
      while (!condition())
      {
        Require(Clock::now() < deadline, "active codec rendezvous completes before deadline");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    };
    const auto parked = [&](size_t count) {
      std::lock_guard lock(trace.mutex);
      return trace.parked_count == count;
    };
    for (size_t i = 0; i < reads; ++i)
      Require(io.RequestLoad(read_coord, storage, registry, folder, token, {}, 720 + i),
              "start a reader in each available terrain read slot");
    // The remaining shared worker runs the column operations in order while
    // real reads hold the other worker slots.
    wait_for([&] { return parked(reads); });
    auto credit = io.ReserveTerrainWrites(4);
    Require(credit != nullptr, "reserve one credit for a real four-operation save batch");
    io.QueueTerrainColumnSave(std::move(credit), save_column, 0, 1, 2, storage, folder, world,
                              std::make_shared<PersistedColumnLight>(), 715);
    Require(io.RequestSaveColumnLightFlags(folder, 730, {{read_coord.x, read_coord.z}}, "active-codecs"),
            "start the separate light flag writer");
    wait_for([&] { return trace.first_save_waiting.load(); });
    auto receipt = io.DrainSaves();
    Require(receipt.size() == 1 && receipt.front().success && receipt.front().saveBatchId == 715 &&
                receipt.front().operation == AsyncSaveOperation::LightReceipts,
            "first drain transfers the real receipt acknowledgement");
    trace.resume_first_save.store(true);
    wait_for([&] { return parked(participants); });
    auto slice = io.DrainSaves();
    Require(slice.size() == 1 && slice.front().success && slice.front().saveBatchId == 715 &&
                slice.front().coord == save_column && slice.front().writeCredit == receipt.front().writeCredit,
            "the second drain transfers a distinct acknowledgement with the same write credit");

    std::array<AsyncIoStorageIdentity, 64> queue_shared{}, scratch{};
    const auto roots = io.InspectBorrowedIoRoots(phase, storage, registry);
    const auto join = [&](const AsyncIoReturnedBatches *returned, size_t count) {
      const auto queues = io.InspectRetainedIo(queue_shared.data(), queue_shared.size(), &phase, returned, count);
      return std::pair{
          JoinAsyncIoWorkers(phase, roots, queues, queue_shared.data(), queues.shared_blocks,
                             trace.parked.data(), participants, scratch.data(), scratch.size()),
          queues.shared_aliases};
    };
    const std::array returned{AsyncIoReturnedBatches{nullptr, &receipt, nullptr},
                              AsyncIoReturnedBatches{nullptr, &slice, nullptr}};
    const auto [partial, partial_delivery_aliases] = join(returned.data(), 1);
    const auto [joined, delivery_aliases] = join(returned.data(), returned.size());
    const std::array repeated{returned.front(), returned.front()};
    const bool duplicate_refused = !join(repeated.data(), repeated.size()).first.supported;
    StlSourceStorage returned_slots, returned_backing;
    for (const auto *delivery : {&receipt, &slice})
    {
      returned_slots.Buffer(delivery->capacity(), sizeof(AsyncChunkSaveRequest));
      returned_backing.Text(delivery->front().worldFolder);
      returned_backing.Text(delivery->front().error);
    }
    Require(partial.supported && joined.supported && duplicate_refused &&
                partial.admitted_slots == joined.admitted_slots &&
                joined.admitted_slots == std::array<size_t, kAsyncIoCreditKinds>{reads, 4, 1, 0} &&
                joined.returned_slots == returned_slots.bytes.requested &&
                joined.returned_backing == returned_backing.bytes.requested &&
                joined.shared_blocks == partial.shared_blocks && joined.shared_bytes == partial.shared_bytes &&
                joined.shared_aliases == partial.shared_aliases && delivery_aliases == partial_delivery_aliases + 1 &&
                joined.returned_slots > partial.returned_slots && joined.returned_backing > partial.returned_backing,
            "both actual delivery buffers are counted and their one write credit remains shared");

    std::vector<AsyncChunkLoadResult> cleared_loads;
    cleared_loads.reserve(3);
    const std::array caller_cohort{AsyncIoReturnedBatches{&cleared_loads, &receipt, nullptr},
                                   AsyncIoReturnedBatches{nullptr, &slice, nullptr}};
    const auto delivered = io.InspectRetainedIo(queue_shared.data(), queue_shared.size(), &phase,
                                               caller_cohort.data(), caller_cohort.size());
    const auto names_with_deliveries = MeasureAsyncIoWithReturnedBacking(delivered);
    const size_t cleared_slots = cleared_loads.capacity() * sizeof(AsyncChunkLoadResult);
    Require(names_with_deliveries.supported && delivered.returned[0] == 0 &&
                delivered.returned_slots_bytes[0] == cleared_slots &&
                delivered.returned_slots_bytes[1] == joined.returned_slots &&
                delivered.returned_backing == joined.returned_backing &&
                delivered.returned_credit_aliases == 2 &&
                delivered.returned_credit_aliases_in_retained == 2 &&
                names_with_deliveries.requested == MeasureRetainedAsyncIoBacking(delivered).requested +
                    cleared_slots + joined.returned_slots + joined.returned_backing +
                    delivered.shared_bytes - delivered.retained_shared_bytes,
            "the caller retains empty load slots and two save ACKs with one credit already in the queues");

    const auto retained = io.InspectRetainedIo(queue_shared.data(), queue_shared.size(), &phase);
    const auto retained_end = queue_shared.begin() + retained.shared_blocks;
    const auto workers_end = trace.parked.begin() + participants;
    const auto writer_position = std::find_if(trace.parked.begin(), workers_end,
        [](const auto *sample) { return sample && sample->kind == AsyncIoJobKind::Save; });
    Require(writer_position != workers_end, "a real writer is parked in the codec");
    const auto *writer = *writer_position;
    const auto overlap = [&](const AsyncIoWorkerSample &worker) {
      return JoinAsyncIoWorkerAndRetained(worker, retained, queue_shared.data(), queue_shared.size());
    };
    const auto working = overlap(*writer);
    Require(working.joined.supported && working.credit_aliases == 1 && working.shared_overlap > 0 &&
                working.retained.requested == MeasureRetainedAsyncIoBacking(retained).requested &&
                working.joined.requested ==
                    working.retained.requested + working.worker.requested - working.shared_overlap,
            "the active writer and pending cleanup share a credit counted once");
    auto foreign = *writer;
    foreign.sources.io = 0;
    Require(!overlap(foreign).joined.supported,
            "a worker from another I/O owner cannot attest retained overlap");
    const auto alias = std::find_if(queue_shared.begin(), retained_end, [&](const auto &node) {
      return node.credit_slots && std::any_of(writer->shared.begin(), writer->shared.end(), [&](const auto &owned) {
        return node.allocation == owned.allocation;
      });
    });
    Require(alias != retained_end, "the shared credit is present in the retained queue");
    ++alias->bytes;
    Require(!overlap(*writer).joined.supported,
            "conflicting bytes for a shared credit are rejected");

    size_t input = 0, output = 0, scratch_bytes = 0, stack = 0, writers = 0, flag_writers = 0;
    for (size_t i = 0; i < participants; ++i)
    {
      const auto &sample = *trace.parked[i];
      const auto &codec = sample.codec;
      input += codec.input_bytes;
      output += codec.output_bytes;
      scratch_bytes += codec.scratch_bytes;
      stack += codec.stack_buffer_bytes;
      if (sample.kind == AsyncIoJobKind::Load)
        Require(codec.kind == IoCodecKind::BinaryRead && codec.input_bytes == sample.input_bytes &&
                    codec.input_bytes > 0 && codec.output_bytes > 0,
                "binary input storage is owned and counted by its load result");
      else if (sample.kind == AsyncIoJobKind::Save)
      {
        ++writers;
        Require(codec.kind == IoCodecKind::BinaryWrite && codec.output_bytes > 0,
                "binary writer holds its live encoded buffer");
      }
      else if (sample.kind == AsyncIoJobKind::Flags)
      {
        ++flag_writers;
        Require(codec.kind == IoCodecKind::FlagsWrite && codec.stack_buffer_bytes > 0,
                "flag worker holds its live streaming row");
      }
    }
    Require(writers == 1 && flag_writers == 1 && stack > 0 &&
                joined.local_backing >= input + output + scratch_bytes,
            "joined heap owns all live codec buffers once while stack is reported separately");
    phase.Close();
    trace.released.store(true);
    Require(io.WaitIdleFor(std::chrono::seconds(6)) &&
                io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(6)) &&
                !trace.timed_out.load(), "active codec work finishes without reaching a fixture deadline");
    auto later = io.DrainSaves();
    Require(later.size() == 2 && std::all_of(later.begin(), later.end(), [&](const auto &ack) {
      return ack.success && ack.saveBatchId == 715 && ack.writeCredit == receipt.front().writeCredit;
    }), "all four operations finish with the exact shared save credit");
    nlohmann::json history = nlohmann::json::object();
    if (observe_delivery)
    {
      io.WorkerProbe = nullptr;
      auto loads = io.DrainLoads();
      auto flags = io.DrainColumnLightFlagsSaves();
      Require(loads.size() == reads && reads && std::all_of(loads.begin(), loads.end(),
                  [](const auto &load) { return load.decodedBuffer != nullptr; }) &&
              flags.size() == 1 && flags.front().revision == 730 && flags.front().success,
              "predecessor read and flag results remain live");
      std::vector<AsyncChunkLoadResult> successor;
      std::vector<AsyncChunkSaveRequest> cleanup;
      std::vector<AsyncColumnLightFlagsSaveResult> next_flags;
      std::array batches{AsyncIoReturnedBatches{&loads, &receipt, &flags},
                         AsyncIoReturnedBatches{&cleared_loads, &slice, nullptr},
                         AsyncIoReturnedBatches{nullptr, &later, nullptr},
                         AsyncIoReturnedBatches{&successor, &cleanup, &next_flags}};
      using Counts = std::array<size_t, 4>;
      using Rows = std::array<size_t, 3>;
      const auto record = [&](const char *name, Counts credits, Rows ready, Rows held) {
        AllocatorSourcePhase idle(NewRootStorageEpoch(), 0);
        const auto live = io.ReadAdmissionSource();
        const auto root = io.InspectBorrowedIoRoots(idle, storage, registry);
        const auto inspect = [&] {
          return io.InspectRetainedIo(queue_shared.data(), queue_shared.size(), &idle,
                                      batches.data(), batches.size());
        };
        const auto combine = [&](const AsyncIoStorage &q) {
          return JoinAsyncIoWorkers(idle, root, q, queue_shared.data(), q.shared_blocks,
                                    nullptr, 0, scratch.data(), scratch.size());
        };
        const auto q = inspect();
        const auto total = combine(q);
        const auto backing = MeasureAsyncIoWithReturnedBacking(q);
        Require(io.IsAdmissionSourceBound(live) && live.admitted == credits && live.completed == ready &&
                q.completed == ready && q.returned == held && total.admitted_slots == credits &&
                total.supported && backing.supported && !backing.overflow &&
                total.requested == backing.requested + root.disk_index.requested, name);
        StlSourceStorage vectors;
        for (const auto &batch : batches)
        {
          if (batch.loads) vectors.VectorBacking(*batch.loads);
          if (batch.saves) vectors.VectorBacking(*batch.saves);
          if (batch.flags) vectors.VectorBacking(*batch.flags);
        }
        Require(vectors.bytes.supported && total.returned_slots == vectors.bytes.requested,
                "every delivery vector retains independent capacity");
        if (!loads.empty())
        {
          batches[0].loads = nullptr;
          const auto missing = inspect();
          Require(!combine(missing).supported, "missing load delivery leaves unmatched credit");
          batches[0].loads = &loads;
        }
        history[name] = {{"credits", credits}, {"ready", ready}, {"held", held},
                         {"returned_slots", total.returned_slots}, {"returned_payload", total.returned_backing},
                         {"credit_aliases", q.returned_credit_aliases}, {"backing", backing.requested},
                         {"index", root.disk_index.requested}, {"total", total.requested}};
      };
      record("held", {reads,4,1,0}, {}, {reads,4,1});
      Require(!io.RequestSaveColumnLightFlags(folder, 731, {}) &&
              io.RequestLoad(read_coord, storage, registry, folder, token, {}, 740) &&
              io.RequestRemoveChunkSlices({8,0,0}, 0, 0, storage, folder, 741) &&
              io.WaitIdleFor(std::chrono::seconds(6)), "successor ready under held flag pressure");
      record("overlap", {reads+1,5,1,0}, {1,1,0}, {reads,4,1});
      successor = io.DrainLoads();
      cleanup = io.DrainSaves();
      Require(successor.size() == 1 && successor.front().demandId == 740 && successor.front().decodedBuffer &&
              cleanup.size() == 1 && cleanup.front().success && cleanup.front().saveBatchId == 741,
              "current read and cleanup delivered");
      receipt.clear();
      slice.clear();
      record("partial", {reads+1,5,1,0}, {}, {reads+1,3,1});
      later.clear();
      flags.clear();
      loads.clear();
      record("successor", {1,1,0,0}, {}, {1,1,0});
      Require(io.RequestSaveColumnLightFlags(folder, 731, {}) &&
              io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(6)), "flag admission resumes");
      next_flags = io.DrainColumnLightFlagsSaves();
      Require(next_flags.size() == 1 && next_flags.front().revision == 731 && next_flags.front().success,
              "new flag revision delivered");
      record("resumed", {1,1,1,0}, {}, {1,1,1});
      next_flags.clear();
      successor.clear();
      cleanup.clear();
      record("retired", {}, {}, {});
    }
    return {{"delivery", history}, {"read_workers", reads}, {"participants", participants}, {"dedicated_writer", dedicated_writer},
            {"write_workers", writers},
            {"flag_workers", flag_writers}, {"codec_input_bytes", input}, {"codec_output_bytes", output},
            {"codec_scratch_bytes", scratch_bytes}, {"codec_stack_bytes", stack},
            {"joined_local_bytes", joined.local_backing}, {"admitted_slots", joined.admitted_slots},
            {"single_returned_slots", partial.returned_slots}, {"single_returned_backing", partial.returned_backing},
            {"returned_slots", joined.returned_slots}, {"returned_backing", joined.returned_backing},
            {"shared_backing_bytes", joined.shared_bytes}, {"shared_aliases", joined.shared_aliases},
            {"queue_and_delivery_shared_aliases", delivery_aliases},
            {"queued_or_active_callable_bytes", joined.callable_bytes},
            {"queued_or_active_capture_bytes", joined.captured_backing}, {"pool_slots_bytes", joined.queue_slots},
            {"completion_slots_bytes", joined.completion_slots}, {"disk_index_bytes", joined.disk_index_requested},
            {"joined_requested_bytes", joined.requested}, {"repeated_delivery_refused", duplicate_refused},
            {"shared_credit_visible_in_partial", partial.supported}};
  }

  static nlohmann::json CheckJsonAndCancellation(const std::string &folder, UBlockWorld &world,
                                                UBlockRegistry &registry)
  {
    using Kind = AsyncIoJobKind;
    using Stage = AsyncIoWorkerStage;
    AllocatorSourcePhase phase(NewRootStorageEpoch(), 1);
    WorkerTrace trace;
    auto cancellation = std::make_shared<std::atomic<bool>>(false);
    std::weak_ptr<std::atomic<bool>> weak = cancellation;
    const AsyncIoWorkerProbe probe{phase, &trace, WorkerTrace::Sample};
    UChunkStorageService storage({ChunkWriteFormat::Json, false});
    UAsyncChunkIO io;
    ReleaseWorkers release{phase, trace};
    io.WorkerProbe = &probe;
    const glm::ivec3 receipt_coord{0, 0, 0};
    io.RequestLoad(receipt_coord, storage, registry, folder, {receipt_coord, 1},
                   {}, 799, true);
    Require(io.WaitIdleFor(std::chrono::seconds(6)), "receipt read finishes");
    const auto completed_receipt = Inspect(io);
    auto receipt_result = io.DrainLoads();
    const auto *receipt_codec = trace.FindCodec(IoCodecKind::ReceiptRead, 799);
    const auto *receipt_validation = trace.FindCodec(IoCodecKind::ReceiptValidation, 799);
    const auto *receipt_checksum = trace.FindCodec(IoCodecKind::ReceiptChecksum, 799);
    Require(receipt_result.size() == 1 && receipt_result[0].columnLight &&
                receipt_result[0].columnLight->size() == 1 && receipt_codec &&
                !receipt_codec->scratch_bytes && receipt_codec->output_bytes &&
                receipt_codec->stack_buffer_bytes > 4096,
            "physical receipt read publishes typed output with bounded stack backing");
    for (const auto *sample : {receipt_validation, receipt_checksum})
      Require(sample && sample->supported && sample->scratch_bytes > receipt_codec->scratch_bytes &&
                  sample->output_bytes && sample->output_bytes < receipt_codec->output_bytes &&
                  sample->stack_buffer_bytes == receipt_codec->stack_buffer_bytes +
                      (sample == receipt_checksum ? persisted_light_detail::kReceiptEncodingBufferBytes : 0),
              "inner receipt windows preserve the live reader backing and checksum buffer");
    SectionLightRestoreQueue restore;
    std::weak_ptr<const PersistedColumnLight> weak_column = receipt_result[0].columnLight;
    std::weak_ptr<const PersistedSectionLight> weak_section = receipt_result[0].columnLight->front();
    Require(completed_receipt.retained_supported && completed_receipt.completed[0] == 1 &&
                io.GetOutstandingLoadCount() == 1 &&
                restore.Offer(receipt_result[0].columnLight->front(), receipt_result[0].token.sequence),
            "the returned load keeps a credit while the restore queue takes the same section");
    const auto restore_bytes = restore.RetainedBytes();
    receipt_result.clear();
    Require(io.GetOutstandingLoadCount() == 0 && weak_column.expired() && !weak_section.expired() &&
                restore.Size() == 1 && restore_bytes > 0,
            "releasing the returned result retires the column wrapper and keeps only the pending section");
    restore.CancelColumn(receipt_coord);
    Require(weak_section.expired() && restore.Size() == 0 && restore.RetainedBytes() == 0,
            "column cancellation retires the last restored payload owner");
    trace.cancel_on_decode = cancellation.get();
    const glm::ivec3 coord{2, 0, 0};
    const auto base = coord * CHUNK_SIZE;
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int y = 0; y < CHUNK_SIZE; ++y)
        for (int x = 0; x < CHUNK_SIZE; ++x)
          world.SetBlock(base + glm::ivec3(x, y, z), 8);
    const auto water = FluidCellState::Flowing(3, true).WithKind(FluidKind::Water);
    world.SetBlock(base, 9);
    world.SetFluidState(base, water);
    io.RequestSave(coord, storage, folder, world, registry, {coord, 1}, 800);
    Require(io.WaitIdleFor(std::chrono::seconds(6)), "JSON save finishes");
    const auto saves = io.DrainSaves();
    Require(saves.size() == 1 && saves[0].success && saves[0].format == ChunkDiskFormat::Json,
            "real JSON save publishes");
    const auto file_size = std::filesystem::file_size(
        storage.ChunkFilePath(saves[0].worldFolder, saves[0].coord, saves[0].format));
    UBlockWorld cold;
    Require(file_size <= UJsonChunkSerializer::MaxFrameBytes() &&
                storage.LoadChunk(coord, cold, folder, registry) == CHUNK_VOLUME &&
                cold.GetBlock(base) == 9 &&
                PackFluidCellState(cold.GetFluidState(base)) == PackFluidCellState(water) &&
                cold.GetBlock(base + glm::ivec3(CHUNK_SIZE - 1)) == 8,
            "the physical dense JSON file reloads the complete chunk and its falling water");
    io.RequestLoad(coord, storage, registry, folder, {coord, 1}, cancellation, 801);
    Require(io.WaitIdleFor(std::chrono::seconds(6)) && io.CompletedLoadsEmpty(),
            "active cancellation suppresses result publication");
    auto *save = trace.Find(Kind::Save, Stage::Encoded, 800);
    auto *decoded = trace.Find(Kind::Load, Stage::Decoded, 801);
    auto *cancelled = trace.Find(Kind::Load, Stage::Cancelled, 801);
    const auto *json_write = trace.FindCodec(IoCodecKind::JsonWrite, 800);
    const auto *json_read = trace.FindCodec(IoCodecKind::JsonRead, 801);
    Require(save && save->encoded_bytes && decoded && !decoded->input_bytes &&
                decoded->decoded_bytes && cancelled && !cancelled->input_bytes &&
                cancelled->decoded_bytes == decoded->decoded_bytes &&
                json_write && !json_write->scratch_bytes && json_write->stack_buffer_bytes == 64 &&
                json_write->output_bytes == save->encoded_bytes &&
                save->encoded_bytes == file_size + NameStorageAlignmentSlack(static_cast<size_t>(file_size)) &&
                save->sources.shared_bytes &&
                json_read && !json_read->scratch_bytes && !json_read->input_bytes &&
                json_read->output_bytes + sizeof(UChunkBuffer) == decoded->decoded_bytes &&
                !trace.Find(Kind::Load, Stage::BeforePublish, 801),
            "active cancellation retires decoded source without publication");
    cancellation.reset();
    Require(weak.expired() && Inspect(io).shared_blocks == 4 && !trace.overflow,
            "cancelled source leaves no retained I/O owner");
    return {{"json_encoded", save->encoded_bytes}, {"json_input", decoded->input_bytes},
            {"decoded_backing", decoded->decoded_bytes}, {"cancelled_before_publish", true},
            {"json_write_scratch", json_write->scratch_bytes},
            {"json_write_file_bytes", file_size}, {"json_write_voxels", CHUNK_VOLUME},
            {"json_write_reloaded_fluid", PackFluidCellState(cold.GetFluidState(base))},
            {"json_write_shared_bytes", save->sources.shared_bytes},
            {"json_write_stack_buffer", json_write->stack_buffer_bytes},
            {"json_read_scratch", json_read->scratch_bytes},
            {"receipt_read_scratch", receipt_codec->scratch_bytes},
            {"receipt_read_output", receipt_codec->output_bytes},
            {"receipt_validation_scratch", receipt_validation->scratch_bytes},
            {"receipt_checksum_scratch", receipt_checksum->scratch_bytes},
            {"receipt_checksum_stack", receipt_checksum->stack_buffer_bytes},
            {"receipt_prefix_output", receipt_validation->output_bytes},
            {"receipt_read_stack_buffer", receipt_codec->stack_buffer_bytes},
            {"receipt_restore_payload", restore_bytes}, {"receipt_restore_handoff", true}};
  }

  static nlohmann::json CheckStreamingJson(const std::filesystem::path &root, UBlockRegistry &registry)
  {
    using Kind = AsyncIoJobKind;
    using Stage = AsyncIoWorkerStage;
    UChunkStorageService storage;
    const auto folder = root.string();
    const glm::ivec3 coord(1, -2, 2);
    const auto first = coord * CHUNK_SIZE;
    const auto path = storage.ChunkFilePath(folder, coord, ChunkDiskFormat::Json);
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    constexpr size_t repeated = 32768;
    constexpr size_t extension_bytes = 128 * 1024;
    {
      std::ofstream file(path, std::ios::binary);
      // Duplicate members keep their last value, including the voxel array.
      file << R"({"format_version":9,"format_version":2,"cx":99,"cx":1,"cy":-2,"cz":2,)"
              R"("voxels":[{"lx":4,"ly":4,"lz":4,"id":8}],"extra":{"voxels":[[1],false],"text":"two  spaces and \"quotes\""},)"
              R"("extended_note":")" << std::string(extension_bytes, 'x') << R"(","voxels":[)";
      constexpr std::string_view same = R"({"lx":0,"ly":0,"lz":0,"id":8},)";
      for (size_t i = 0; i < repeated; ++i)
        file << same;
      file << R"({"lx":0,"ly":0,"lz":0,"type":"stone","id":8,"\u0069d":9,"fluid":0,"fluid":27},)"
              R"({"lx":0,"ly":0,"lz":0,"id":0},)"
              R"({"lx":1,"ly":0,"lz":0,"type":"stone"}],"weather_state":false,)"
              R"("weather_state":{"surface_wetness":0.25,"last_update_sec":125}})";
      std::array<char, 4096> whitespace;
      whitespace.fill(' ');
      for (int i = 0; i < 2048; ++i)
        file.write(whitespace.data(), whitespace.size());
      file.close();
      Require(file.good(), "write a real JSON file with repeated cells and trailing whitespace");
    }
    const auto extent = std::filesystem::file_size(path);
    AllocatorSourcePhase phase(NewRootStorageEpoch(), 1);
    WorkerTrace trace;
    const AsyncIoWorkerProbe probe{phase, &trace, WorkerTrace::Sample};
    UAsyncChunkIO io;
    io.WorkerProbe = &probe;
    const ChunkGenerationToken token{{coord.x, 0, coord.z}, 1};
    const auto load = [&](uint64_t demand, bool withhold = false) {
      Require(io.RequestLoad(coord, storage, registry, folder, token, {}, demand, false, withhold) &&
                  io.WaitIdleFor(std::chrono::seconds(8)), "real JSON source finishes on the worker");
      auto results = io.DrainLoads();
      Require(results.size() == 1 && !results.front().payload.capacity(),
              "the result does not retain raw JSON bytes");
      return std::move(results.front());
    };
    size_t decoded_bytes = 0;
    constexpr uint8_t falling_water = 27;
    {
      const auto result = load(810);
      const auto *decoded = trace.Find(Kind::Load, Stage::Decoded, 810);
      const auto *codec = trace.FindCodec(IoCodecKind::JsonRead, 810);
      Require(result.success && result.decodedBuffer && result.decodedBuffer->HasDecodedTerrainFrame(coord) &&
                  result.decodedBuffer->GetBlock(first) == 9 &&
                  result.decodedBuffer->GetFluidPacked(first) == falling_water &&
                  result.decodedBuffer->GetBlock(first + glm::ivec3(1, 0, 0)) == 8 &&
                  result.decodedBuffer->GetBlock(first + glm::ivec3(4)) == BLOCK_AIR &&
                  decoded && !decoded->input_bytes && decoded->decoded_bytes &&
                  codec && !codec->scratch_bytes && !codec->input_bytes &&
                  !trace.Find(Kind::Load, Stage::ReadBytes, 810),
              "large JSON streams directly into legacy-compatible terrain fields");
      UBlockWorld installed;
      Require(ApplyTerrainSliceLoad(installed, coord, result.decodedBuffer.get(), nullptr, result.token,
                                    token.sequence, false) &&
                  installed.GetChunkManager().HasDecodedTerrainSlice(coord) &&
                  PackFluidCellState(installed.GetFluidState(first)) == falling_water,
              "the main-thread commit accepts the decoded worker frame and preserves its packed fluid");
      decoded_bytes = decoded->decoded_bytes;
    }
    UBlockWorld cold;
    Require(storage.LoadChunk(coord, cold, folder, registry) == 2 &&
                cold.GetBlock(first) == 9 &&
                PackFluidCellState(cold.GetFluidState(first)) == falling_water &&
                cold.GetChunkManager().GetChunk(coord)->GetWeatherLastUpdateSec() == 125,
            "the synchronous route uses the same JSON fields");
    {
      const auto refused = load(811, true);
      Require(refused.success && refused.injectedInvalidFrame && refused.decodedBuffer &&
                  refused.decodedBuffer->HasGeometryPayload() &&
                  !refused.decodedBuffer->HasDecodedTerrainFrame(coord),
              "the controlled refusal keeps its diagnostic data unsealed");
    }
    {
      const auto recovered = load(812);
      Require(recovered.success && recovered.decodedBuffer && recovered.decodedBuffer->HasDecodedTerrainFrame(coord),
              "the real file remains available to retry");
    }
    std::ofstream(path, std::ios::binary | std::ios::app).put('x');
    {
      const auto invalid = load(813);
      Require(invalid.decodedBuffer && !invalid.decodedBuffer->HasDecodedTerrainFrame(coord) &&
                  storage.LoadChunk(coord, cold, folder, registry) < 0 && cold.GetBlock(first) == 9 &&
                  PackFluidCellState(cold.GetFluidState(first)) == falling_water &&
                  cold.GetChunkManager().HasUnresolvedTerrainColumnRead(coord),
              "a syntax error after the document cannot authorize changing live terrain");
    }
    Require(!trace.overflow && !io.GetOutstandingLoadCount(), "streamed JSON reads release all credits");
    return {{"status", "PASS"}, {"file_bytes", extent}, {"repeated_voxels", repeated},
            {"ignored_string_bytes", extension_bytes},
            {"installed_packed_fluid", falling_water}, {"worker_committed_fluid", true},
            {"decoded_ready_bytes", decoded_bytes}, {"raw_buffer_bytes", 0},
            {"duplicate_members", true}, {"legacy_names", true}, {"withheld_and_retried", true},
            {"trailing_syntax_rejected", true}, {"outstanding_after", io.GetOutstandingLoadCount()}};
  }

  static nlohmann::json CheckLegacySyntheticJson(const std::filesystem::path &root)
  {
    UChunkStorageService storage;
    const auto folder = root.string();
    const glm::ivec3 coord{2, -2, 2};
    const auto cell = coord * CHUNK_SIZE;
    const auto path = storage.ChunkFilePath(folder, coord, ChunkDiskFormat::Json);
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    const std::string name = "fixture_legacy_missing_block_" + std::string(32768, 'n');
    const auto install = [&](const std::string &stored_name) {
      std::ofstream file(path, std::ios::binary);
      file << R"({"voxels":[{"lx":0,"ly":0,"lz":0,"type":")" << stored_name << R"("}]})";
      file.close();
      Require(file.good(), "write the physical legacy synthetic chunk");
    };
    install(name);
    auto placeholder = std::make_shared<UPlaceholderTextureCache>(root / "placeholders", 16, glm::vec3(0.2f), 8);
    auto merge = std::make_shared<UBlockMergeRegistry>();
    merge->Rebuild({}, placeholder, 16);
    UBlockRegistry registry(nullptr);
    registry.SetMergeRegistry(merge);
    UAsyncChunkIO io;
    Require(io.RequestLoad(coord, storage, registry, folder, {coord, 1}, {}, 820, false) &&
                io.WaitIdleFor(std::chrono::seconds(8)), "resolve the legacy name on the disk worker");
    constexpr BlockId id = kRuntimeBlockIdMin;
    {
      const auto ready = io.DrainLoads();
      Require(ready.size() == 1 && ready.front().success && ready.front().decodedBuffer &&
                  ready.front().decodedBuffer->HasDecodedTerrainFrame(coord) &&
                  ready.front().decodedBuffer->GetBlock(cell) == id,
              "the worker decodes the new synthetic ID");
    }
    const auto cache = MeasurePlaceholderSourceInput(*placeholder);
    const auto owner = InspectMergeTargetInput(*merge);
    Require(cache.supported && !cache.overflow && owner.supported && !owner.overflow &&
                cache.pixel_count == 6 && placeholder->GetEntryCount() == 6,
            "capture the real matched process registry and six cached faces after delivery");
    // Older data could qualify a name from a pack that is absent now.
    install("unavailable_pack::" + name);
    UBlockWorld cold;
    const auto *reverse = merge->GetTypeNameById(id);
    Require(storage.LoadChunk(coord, cold, folder, registry) == 1 && cold.GetBlock(cell) == id &&
                merge->LookupBlockName(name) == id && reverse && *reverse == name &&
                merge->GetCubeDescriptors().size() == 1 && merge->GetCubeDescriptors().front().Name == name &&
                !io.GetOutstandingLoadCount() && placeholder->GetEntryCount() == 6,
            "cold qualified reload reuses the same complete catalog entry and cache");
    const auto composition = CheckJoinedExecution(folder, coord, storage, registry);
    Require(composition.at("registry_merge_roots") == 1 && composition.at("registry_placeholder_roots") == 1,
            "the physical legacy phase joins its actual merge registry and cache once");
    return {{"status", "PASS"}, {"id", id}, {"entries", 1}, {"worker_decode", true}, {"cold_reload", true},
            {"legacy_name_bytes", name.size()}, {"cache_rows", cache.pixel_count},
            {"cache_pixel_requests", cache.pixel_heap_upper}, {"registry_upper", owner.heap_upper},
            {"cache_structure_upper", cache.structural_heap_upper}, {"qualified_fallback", true},
            {"joined_execution", composition}};
  }

  static nlohmann::json CheckSaveSnapshotQueue(const std::filesystem::path &root)
  {
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    constexpr auto limit = UAsyncChunkIO::kMaxOutstandingWrites;
    using ChunkControl = std::_Ref_count_resource<UChunk *, std::default_delete<UChunk>>;
    using LightControl = std::_Ref_count_obj2<SectionLightField>;
    constexpr size_t bytes_per_snapshot = sizeof(UChunk) + sizeof(ChunkControl) + sizeof(LightControl);
    UBlockWorld world;
    const glm::ivec3 local{1, 2, 3};
    for (size_t i = 0; i < limit; ++i)
      world.SetBlock(glm::ivec3(static_cast<int>(i) * CHUNK_SIZE, 0, 0) + local, 8);
    const glm::ivec3 first_coord(0);
    auto *chunk = world.GetChunkManager().GetChunk(first_coord);
    chunk->SetFluidLocal(local, FluidCellState::Flowing(3).WithKind(FluidKind::Water));
    chunk->SetWeatherState(0.75f, 71.125);
    SectionLightVolume volume;
    volume.cells.fill(0x53);
    Require(chunk->ReplaceComputedLightVolume(volume, true, true), "the queued source has padded light to retire");
    std::weak_ptr<const SectionLightVolume> padded = chunk->GetSectionLightField().GetPaddedData();

    UChunkStorageService storage;
    UBlockRegistry registry(nullptr);
    const auto expected = storage.SerializeChunk(first_coord, *chunk, registry).bytes;
    const auto folder = root.string();
    UAsyncChunkIO io;
    Gate gate;
    Release release{gate};
    Park(io, gate, false);
    for (size_t i = 0; i < limit; ++i)
    {
      const glm::ivec3 coord{static_cast<int>(i), 0, 0};
      Require(io.RequestSave(coord, storage, folder, world, registry, {coord, 1}, i + 1),
              "reserve and capture each queued snapshot up to capacity");
    }
    Require(io.GetOutstandingWriteCount() == limit && !padded.expired() &&
                !io.RequestSave(first_coord, storage, folder, world, registry, {first_coord, 1}, limit + 1),
            "full admission preserves the live field and refuses another capture");
    const auto queued_source=Admission(io);

    std::vector<AsyncIoStorageIdentity> scratch(3 * limit + 16);
    const auto capacity = io.InspectRetainedIo(scratch.data(), scratch.size());
    size_t chunks = 0, fields = 0, snapshot_bytes = 0;
    for (size_t i = 0; i < capacity.shared_blocks; ++i)
    {
      const auto &owner = scratch[i];
      if (owner.bytes == sizeof(ChunkControl) && owner.backing == sizeof(UChunk))
      {
        ++chunks;
        snapshot_bytes += owner.bytes + owner.backing;
      }
      if (owner.bytes == sizeof(LightControl) && !owner.backing)
      {
        ++fields;
        snapshot_bytes += owner.bytes;
      }
    }
    Require(capacity.retained_supported && capacity.queued[static_cast<size_t>(AsyncIoJobKind::Save)] == limit &&
                !capacity.completed_backing && chunks == limit && fields == limit &&
                snapshot_bytes == limit * bytes_per_snapshot,
            "all queued snapshot requests match the detached chunk and field layout");

    world.Clear();
    Require(padded.expired(), "queued snapshots release the old world's padded field before workers run");
    padded.reset();
    gate.released.store(true);
    Require(io.WaitIdleFor(std::chrono::seconds(20)), "all distinct detached saves reach their completion");
    const auto completed = io.InspectRetainedIo(scratch.data(), scratch.size());
    Require(completed.supported &&
                std::none_of(scratch.begin(), scratch.begin() + completed.shared_blocks, [](const auto &owner) {
                  return owner.backing || owner.bytes == sizeof(LightControl);
                }), "completed results retain no chunk or light snapshot");
    auto results = io.DrainSaves();
    Require(results.size() == limit && io.GetOutstandingWriteCount() == limit &&
                std::all_of(results.begin(), results.end(), [](const auto &done) { return done.success; }),
            "every distinct detached snapshot saves while returned receipts retain their credits");
    const auto returned_source=Admission(io);
    StlSourceStorage delivered, texts;
    delivered.Buffer(results.capacity(), sizeof(AsyncChunkSaveRequest));
    for (const auto &result : results)
    {
      texts.Text(result.worldFolder);
      texts.Text(result.error);
    }
    Require(texts.bytes.supported && texts.bytes.requested == completed.completed_backing,
            "moving the returned results preserves exactly the observed live text allocations");
    Require(completed.completed_backing == capacity.queued_backing &&
                completed.completed_slots_bytes[1] == capacity.completed_slots_bytes[1] &&
                completed.completed_slots_bytes[1] == delivered.bytes.requested,
            "only the folder path travels and neither completion ring nor returned cohort needs extra slots");
    results.clear();
    Require(!io.GetOutstandingWriteCount(), "the last returned receipt releases all queued write reservations");
    std::ifstream file(storage.ChunkFilePath(folder, first_coord, ChunkDiskFormat::Binary), std::ios::binary);
    const std::vector<uint8_t> actual{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    Require(actual == expected, "the worker writes the saved block, fluid, light and weather after world retirement");
    return {{"status", "PASS"}, {"limit", limit}, {"chunk_owners", chunks}, {"field_owners", fields},
            {"source_queued",queued_source},{"source_returned",returned_source},{"source_retired",Admission(io)},
            {"snapshot_bytes", bytes_per_snapshot}, {"queued_bytes", snapshot_bytes},
            {"padded_retired_before_write", true}, {"completed_without_snapshot", true},
            {"retired_credits", true}, {"physical_byte_match", true},
            {"write_record_width", sizeof(AsyncChunkSaveRequest)},
            {"completed_slot_request", completed.completed_slots_bytes[1]},
            {"returned_slot_request", delivered.bytes.requested},
            {"completed_text_request", completed.completed_backing},
            {"queued_folder_request", capacity.queued_backing}};
#else
    (void)root;
    return {{"supported", false}};
#endif
  }

  static nlohmann::json CheckCleanupResultStorage(const std::filesystem::path &root)
  {
    namespace fs = std::filesystem;
    constexpr int count = 64;
    constexpr int removable = 31;
    const auto folder = root.string();
    const glm::ivec3 ground{-8, 0, 3};
    UChunkStorageService storage;
    const auto path = [&](int y) {
      return storage.ChunkFilePath(folder, {ground.x, y, ground.z}, ChunkDiskFormat::Binary);
    };
    Require(fs::create_directories(root / "chunks"), "cleanup fixture requires a fresh directory");
    for (int y = 0; y < count; ++y)
    {
      if (y == removable)
        std::ofstream(path(y)).put('0');
      else
      {
        Require(fs::create_directory(path(y)), "create controlled cleanup refusal");
        std::ofstream(fs::path(path(y)) / "owned").put('0');
      }
    }
    UAsyncChunkIO io;
    Require(io.RequestRemoveChunkSlices(ground, 0, count - 1, storage, folder, 71) &&
                io.WaitIdleFor(std::chrono::seconds(6)),
            "run the entire controlled cleanup range");
    auto done = io.DrainSaves();
    Require(done.size() == 1 && !done[0].success && done[0].saveBatchId == 71 &&
                done[0].worldFolder == folder && done[0].cleanupSliceCount == count &&
                done[0].operation == AsyncSaveOperation::SliceRange &&
                done[0].error.find(path(0)) != std::string::npos && !fs::exists(path(removable)) &&
                done[0].error.find(path(count - 1)) == std::string::npos &&
                fs::is_regular_file(fs::path(path(count - 1)) / "owned"),
            "a failed range reports its first file and keeps processing the remaining slices");
    return {{"status", "PASS"}, {"range", count}, {"text_bytes", done[0].error.size()},
            {"last_path_retained", done[0].error.find(path(count - 1)) != std::string::npos},
            {"later_slice_removed", true}};
  }

  static nlohmann::json CheckPoolLifetime(const std::filesystem::path &shutdown,
                                         const std::string &folder, glm::ivec3 coord,
                                         UChunkStorageService &storage, UBlockRegistry &registry)
  {
    struct Worker
    {
      std::thread::id thread;
      UJobThreadPool::StackStorageSnapshot stack;
      bool role_matches{};
#ifdef _WIN32
      struct Close { void operator()(void *handle) const noexcept { CloseHandle(handle); } };
      std::unique_ptr<void, Close> handle;
#endif
    };
    std::array<Worker, 8> seen;
    std::atomic<size_t> next{};
    AllocatorSourcePhase phase(NewRootStorageEpoch(), 1);
    WorkerTrace trace;
    const AsyncIoWorkerProbe probe{phase, &trace, WorkerTrace::Sample};
    Gate gate;
    size_t workers = 0, vector_bytes = 0, reserve = 0, commit = 0;
    std::weak_ptr<std::atomic<bool>> weak;
    Clock::time_point released;
    {
      UAsyncChunkIO io;
      io.WorkerProbe = &probe;
      struct ReleaseGate { Gate &gate; ~ReleaseGate() { gate.released.store(true); } } release{gate};
      const auto park = [&](UJobThreadPool &pool, std::string_view role) {
        const auto slots = pool.GetWorkerStorageSnapshot();
        workers += slots.workers;
        vector_bytes += slots.thread_bytes;
        Require(workers <= seen.size(), "all I/O workers fit the lifecycle sample");
        for (size_t n = 0; n < slots.workers; ++n)
          pool.Enqueue([&, role] {
            auto &worker = seen[next.fetch_add(1)];
            worker.thread = std::this_thread::get_id();
            worker.role_matches = role == CubatariumGetWorkerJobKind();
            worker.stack = UJobThreadPool::GetCurrentThreadStackStorage();
#ifdef _WIN32
            worker.handle.reset(OpenThread(SYNCHRONIZE, FALSE, GetCurrentThreadId()));
#endif
            gate.Run();
          });
      };
      park(io.LoadPool, "ChunkIoLoad");
      if (io.BackgroundIoPool)
        park(*io.BackgroundIoPool, "ChunkIoBackground");
      park(io.ColumnLightFlagsPool, "ColumnLightFlagsSave");
      const auto deadline = Clock::now() + std::chrono::seconds(5);
      while (gate.entered.load() != workers && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      Require(gate.entered.load() == workers && vector_bytes >= workers * sizeof(std::thread),
              "all I/O workers start within the fixture deadline");
      for (size_t i = 0; i < workers; ++i)
      {
        const auto &worker = seen[i];
        Require(worker.role_matches, "actual I/O worker carries its configured role");
        for (size_t j = 0; j < i; ++j)
          Require(seen[j].thread != worker.thread, "each I/O worker started on a distinct thread");
#ifdef _WIN32
        Require(worker.handle && WaitForSingleObject(worker.handle.get(), 0) == WAIT_TIMEOUT &&
                    worker.stack.observed && worker.stack.committed_bytes &&
                    worker.stack.committed_bytes <= worker.stack.reservation_bytes,
                "live Windows I/O worker and its stack are observable");
#endif
        reserve += worker.stack.reservation_bytes;
        commit += worker.stack.committed_bytes;
      }
      auto cancellation = std::make_shared<std::atomic<bool>>(false);
      weak = cancellation;
      io.RequestLoad(coord, storage, registry, folder, {coord, 1}, cancellation, 901);
      io.RequestDiskIndexWarmup(storage, folder);
      io.RequestSaveColumnLightFlags(shutdown.string(), 902, {{0, 0}}, "shutdown");
      released = Clock::now();
    }
    using Kind = AsyncIoJobKind;
    using Stage = AsyncIoWorkerStage;
    Require(Clock::now() - released < std::chrono::seconds(6) && !trace.overflow && weak.expired() &&
                trace.Find(Kind::Load, Stage::BeforePublish, 901) &&
                trace.Find(Kind::Warmup, Stage::Finished, 0) &&
                trace.Find(Kind::Flags, Stage::BeforePublish, 902) &&
                std::filesystem::is_regular_file(shutdown / "column_light.json"),
            "normal destruction drains actual I/O and releases the returned read owner");
#ifdef _WIN32
    for (size_t i = 0; i < workers; ++i)
      Require(WaitForSingleObject(seen[i].handle.get(), 0) == WAIT_OBJECT_0,
              "normal I/O destruction joined every Windows worker");
#endif
    const auto launch = UJobThreadPool::GetWorkerLaunchRequestBytes();
    return {{"workers", workers}, {"vector_bytes", vector_bytes},
            {"launch_request_per_worker", launch}, {"launch_requests", workers * launch},
            {"stack_reservation_bytes", reserve}, {"stack_committed_bytes", commit},
            {"follows_normal_destruction", true}, {"native_exit_observed", reserve != 0}};
  }

  static nlohmann::json RunAdmissionSource(const std::filesystem::path &root,
                                          AsyncIoAdmissionQueryProbe query)
  {
    namespace fs=std::filesystem;
    Require(fs::create_directories(root),"admission source fixture requires fresh output");
    AsyncIoAdmissionSource expired;
    size_t query_requests=SIZE_MAX;
    {
      Gate gate;UAsyncChunkIO io;Release resume{gate};
      Park(io,gate,true);
      const auto source=io.ReadAdmissionSource();
      Require(source.limits==std::array<size_t,4>{256,256,1,1} && source.covered==15 &&
        source.admitted==std::array<size_t,4>{} && source.completed==std::array<size_t,3>{} &&
        source.TotalSlotsUpper()==514 && io.IsAdmissionSourceBound(source),"default actual four-family limits");
      auto missing=source;missing.covered&=~1u;
      auto overflow=source;overflow.limits[0]=SIZE_MAX;
      auto below=source;below.admitted[0]=257;
      auto zero=source;zero.limits[0]=0;
      auto uncovered=source;uncovered.completed[0]=1;
      auto forged=source;forged.limits[0]=257;
      Require(!missing.Complete() && !overflow.TotalSlotsUpper() && !below.Complete() &&
        !zero.Complete() && !uncovered.Complete() && !io.IsAdmissionSourceBound(forged),"unknown/missing/overflow/below-live/forged limits reject");
      {
        UAsyncChunkIO foreign;
        Require(!foreign.IsAdmissionSourceBound(source),"source from another actual IO owner rejects");
      }
      Require(query && query(io,query_requests) && !query_requests,"eight refused-allocation source queries retain no strong owners");
      expired=source;
    }
    Require(!expired.Complete(),"weak source does not keep retired IO counter payloads alive");

    auto definitions=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;
    stone.Physics=BlockPhysicsProfile::Solid();definitions->ReplaceAll({{8,stone}},{{"stone",8}});
    UBlockRegistry registry(nullptr,definitions);UChunkStorageService storage;UBlockWorld world;
    world.SetBlock({1,2,3},8);const glm::ivec3 coord(0);
    auto snapshot=world.GetChunkManager().MakeTerrainSaveSnapshot(coord);
    const auto folder=(root/"reads").string();
    Require(snapshot && storage.SaveChunk(coord,*snapshot,folder,registry),"save owned binary read fixture");
    const auto loads=CheckLoadCredits(folder,coord,storage,registry);
    const auto writes=CheckSaveSnapshotQueue(root/"writes");
    const auto warmup=CheckIndexWarmup(root/"warmup",registry);
    nlohmann::json flag_full,flag_returned,flag_retired;
    {
      UAsyncChunkIO io;
      Require(fs::create_directories(root/"flags"),"create owned flag fixture directory");
      Require(io.RequestSaveColumnLightFlags((root/"flags").string(),1,{}) &&
        io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(5)),"actual one-slot flag write completion");
      flag_full=Admission(io);
      Require(io.GetOutstandingFlagSaveCount()==1 && !io.RequestSaveColumnLightFlags((root/"flags").string(),2,{}),"held flag result refuses second writer");
      auto results=io.DrainColumnLightFlagsSaves();
      Require(results.size()==1 && results[0].success,"actual flag write succeeded");
      auto alias=results;results.clear();flag_returned=Admission(io);
      Require(io.GetOutstandingFlagSaveCount()==1,"returned flag aliases share one credit");
      alias.clear();flag_retired=Admission(io);
      Require(!io.GetOutstandingFlagSaveCount(),"last physical flag owner retires credit");
    }
    return {{"schema","async-io-admission-source-n11-i.v1"},
      {"status","PASS_SCOPED_N11_I_ACTUAL_IO_CREDIT_SOURCE"},{"cases",3},{"query_count",8},{"query_requests",query_requests},
      {"source_limits",{256,256,1,1}},{"source_total_limit",514},{"model_guards",true},{"foreign_and_expired_rejected",true},
      {"loads",loads},{"writes",writes},{"warmup",warmup},
      {"flag_full",flag_full},{"flag_returned",flag_returned},{"flag_retired",flag_retired},
      {"N11_complete",false},{"whole_N_qualified",false}};
  }

  static nlohmann::json Run(const std::filesystem::path &root, bool delivery = false)
  {
    CreditWitnesses witnesses{};
    auto result = RunQueues(root, delivery, witnesses);
    for (auto &counter : witnesses)
    {
      Require(counter.expired(), "destroying the I/O queue retires its credit counters");
      counter.reset();
    }
    result["retired_credit_counters"] = witnesses.size();
    return result;
  }

  using CreditWitnesses = std::array<std::weak_ptr<std::atomic<size_t>>, 8>;

  static nlohmann::json RunQueues(const std::filesystem::path &root, bool delivery,
                                  CreditWitnesses &witnesses)
  {
    namespace fs = std::filesystem;
    Require(fs::create_directories(root), "I/O storage probe requires fresh output");
    const auto folder = root.string();
    const glm::ivec3 coord{0, 0, 0};
    const glm::ivec3 save_coord{1, 0, 0};
    auto definitions = std::make_shared<UBlockDefinitionStorage>();
    BlockDefinition stone;
    stone.Physics = BlockPhysicsProfile::Solid();
    definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
    UBlockRegistry registry(nullptr, definitions);
    UBlockWorld world;
    world.SetBlock({1, 2, 3}, 8);
    for (int i = 0; i < CHUNK_VOLUME; ++i)
    {
      const glm::ivec3 local{i % CHUNK_SIZE, i / CHUNK_SIZE % CHUNK_SIZE, i / (CHUNK_SIZE * CHUNK_SIZE)};
      world.SetBlock(save_coord * CHUNK_SIZE + local, static_cast<BlockId>(UINT16_MAX - i));
    }
    UChunkStorageService storage;
    auto snapshot = world.GetChunkManager().MakeTerrainSaveSnapshot(coord);
    Require(snapshot && storage.SaveChunk(coord, *snapshot, folder, registry), "I/O fixture saves baseline slice");


    AllocatorSourcePhase worker_phase(NewRootStorageEpoch(), 1);
    WorkerTrace worker_trace;
    const AsyncIoWorkerProbe worker_probe{worker_phase, &worker_trace, WorkerTrace::Sample};
    Gate gate;
    UAsyncChunkIO io;
    io.WorkerProbe = &worker_probe;
    // Release before pool destruction on every exit from the fixture.
    Release release{gate};
    const auto parked = Park(io, gate, true);
    auto cancellation = std::make_shared<std::atomic<bool>>(false);
    std::weak_ptr<std::atomic<bool>> weak_cancellation = cancellation;
    auto receipts = std::make_shared<PersistedColumnLight>();
    auto receipt = std::make_shared<PersistedSectionLight>();
    receipt->coord = {0, 1, 0};
    receipt->profile = {0, 31, 8};
    receipt->signature = "io-worker-light-fixture";
    receipt->signature.reserve(4096);
    receipt->inputs.reserve(173);
    for (int x = -1; x <= 1; ++x)
      for (int y = 0; y <= 1; ++y)
        for (int z = -1; z <= 1; ++z)
          receipt->inputs.push_back({{x, y, z}, 1});
    receipt->checksum = persisted_light_detail::Checksum(*receipt);
    receipts->push_back(receipt);
    const auto receipt_refs = receipts.use_count();
    {
      auto excessive_column = std::make_shared<PersistedColumnLight>(*receipts);
      excessive_column->reserve(kMaxColumnLightOwnerCapacity + 1);
      auto excessive_section = std::make_shared<PersistedSectionLight>(*receipt);
      excessive_section->inputs.reserve(kMaxColumnLightBytes / sizeof(PersistedSectionLight::Input) + 1);
      auto excessive_payload = std::make_shared<PersistedColumnLight>();
      excessive_payload->push_back(excessive_section);
      Require(!io.RequestSaveColumnLight(coord, excessive_column, storage, folder) &&
                  !io.RequestSaveColumnLight(coord, excessive_payload, storage, folder) &&
                  io.GetOutstandingWriteCount() == 0 && excessive_column.use_count() == 1 &&
                  excessive_payload.use_count() == 1,
              "oversized receipt capacity is declined before occupying write credits");
    }
    io.RequestLoad(coord, storage, registry, folder, {coord, 1}, cancellation, 100);
    io.RequestLoad(coord, storage, registry, folder, {coord, 1}, cancellation, 101);
    io.RequestSave(save_coord, storage, folder, world, registry, {save_coord, 1}, 200);
    Require(io.RequestSaveColumnLight(coord, receipts, storage, folder, 201) &&
                io.RequestSaveColumnLight(coord, receipts, storage, folder, 202),
            "normal receipt backing is admitted after the controls");
    std::vector<glm::ivec2> complete{{0, 0}};
    complete.reserve(600);
    io.RequestSaveColumnLightFlags(folder, 300, std::move(complete), "io-storage-test");
    io.RequestDiskIndexWarmup(storage, folder);
    io.RequestRemoveChunkSlices({4, 0, 4}, 0, 1, storage, folder, 203);
    io.RequestRemoveTerrainColumn({5, 0, 5}, 16, 0, storage, folder);
    const auto queued = Inspect(io);
    const auto dispatch = io.InspectDispatchStorage(storage, registry);
    UBlockRegistry other_registry(nullptr);
    UChunkStorageService other_storage;
    Require(dispatch && dispatch->pending == queued.queued && dispatch->active == parked &&
                dispatch->callableBytes == queued.callable_bytes &&
                dispatch->admitted == std::array<size_t, 4>{2, 5, 1, 1} &&
                !io.InspectDispatchStorage(other_storage, registry) &&
                !io.InspectDispatchStorage(storage, other_registry),
            "bind all pending I/O to its original world, route and four credit sources");
    Require(queued.retained_supported && !queued.supported && queued.active == parked,
            "queued source is supported while active worker storage remains open");
    Require(queued.queued == std::array<size_t, 6>{2, 1, 2, 1, 1, 2} &&
                queued.callable_bytes && queued.queued_backing >= 600 * sizeof(glm::ivec2) &&
                queued.shared_blocks == 18 && queued.shared_aliases == 11,
            "all six actual queue source kinds and shared aliases");
    Require(receipts.use_count() == receipt_refs + 2 && cancellation.use_count() == 3,
            "diagnostic does not change source references");
    const auto short_scratch = io.InspectRetainedIo(nullptr, 0);
    Require(!short_scratch.retained_supported && short_scratch.scratch_exhausted,
            "missing scratch cannot pass a partial source census");
    receipts.reset();
    receipt.reset();
    gate.released.store(true);
    Require(io.WaitIdleFor(std::chrono::seconds(8)) &&
                io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(8)),
            "I/O fixture runs and publishes before deadline");
    const auto completed = Inspect(io);
    worker_phase.Close();
    auto worker_stages = CheckWorkerTrace(worker_trace);
    const auto file = storage.ChunkFilePath(folder, save_coord, ChunkDiskFormat::Binary);
    const auto encoded_extent = fs::file_size(file);
    UBlockWorld cold;
    Require(encoded_extent == UBinaryChunkSerializer::kMaxWrittenFrameBytes &&
                worker_stages["binary_encoded"] == encoded_extent + NameStorageAlignmentSlack(static_cast<size_t>(encoded_extent)) &&
                storage.LoadChunk(save_coord, cold, folder, registry) == CHUNK_VOLUME &&
                cold.GetBlock(save_coord * CHUNK_SIZE) == UINT16_MAX &&
                cold.GetBlock(save_coord * CHUNK_SIZE + glm::ivec3(CHUNK_SIZE - 1)) == UINT16_MAX - CHUNK_VOLUME + 1,
            "maximum-sized physical CCHK frame reloads every voxel with its original IDs");
    worker_stages["binary_write_file_bytes"] = encoded_extent;
    worker_stages["binary_write_voxels"] = CHUNK_VOLUME;
    Require(completed.supported && completed.completed == std::array<size_t, 3>{2, 5, 1} &&
                completed.completed_backing && completed.shared_blocks == 13 &&
                completed.shared_aliases == 9 && completed.callable_bytes == 0,
            "queue owners retire and both results share the same cancellation control");
    auto reads = io.DrainLoads();
    Require(reads.size() == 2 && reads[0].success && reads[1].success &&
                reads[0].decodedBuffer && reads[1].decodedBuffer,
            "actual terrain reads decode successfully");
    auto flags = io.DrainColumnLightFlagsSaves();
    Require(flags.size() == 1 && flags[0].success && flags[0].revision == 300,
            "actual light flags publish to disk");
    auto saves = io.DrainSaves();
    Require(saves.size() == 5 && std::all_of(saves.begin(), saves.end(),
                [](const auto &save) { return save.success; }), "all actual saves and cleanups succeed");
    cancellation.reset();
    Require(!weak_cancellation.expired() && Inspect(io).shared_blocks == 4 &&
                io.GetOutstandingWriteCount() == saves.size() && io.GetOutstandingFlagSaveCount() == flags.size(),
            "drained results retain cancellation and admission outside the I/O queues");
    reads.clear();
    saves.clear();
    flags.clear();
    Require(weak_cancellation.expired(), "last returned owner retires");
    const auto drained = Inspect(io);
    Require(drained.supported && drained.completed_backing == 0 && drained.shared_blocks == 4 &&
                io.GetOutstandingLoadCount() == 0 && io.GetOutstandingWriteCount() == 0 &&
                io.GetOutstandingFlagSaveCount() == 0,
            "drained queues retain slots and the idle admission counters");
    Require(queued.warmup_keys == 0 && drained.warmup_keys == 0 &&
                io.GetOutstandingIndexWarmupCount() == 0,
            "the warmup job retires without retaining a separate folder history");

    // The fallback route submits saves and warmup to the real load pool.
    Gate cancel_gate;
    UAsyncChunkIO fallback;
    fallback.BackgroundIoPool.reset();
    Release release_cancel{cancel_gate};
    Park(fallback, cancel_gate, false);
    auto refused = std::make_shared<std::atomic<bool>>(false);
    std::weak_ptr<std::atomic<bool>> weak_refused = refused;
    fallback.RequestLoad(coord, storage, registry, folder, {coord, 2}, refused, 400);
    fallback.RequestSave(coord, storage, folder, world, registry, {coord, 2}, 401);
    refused.reset();
    auto fallback_queued = Inspect(fallback);
    const auto shared_jobs = fallback.InspectDispatchStorage(storage, registry);
    Require(shared_jobs && !shared_jobs->separateBackground &&
                shared_jobs->pending == fallback_queued.queued &&
                shared_jobs->callableBytes == fallback_queued.callable_bytes &&
                shared_jobs->admitted == std::array<size_t, 4>{1, 1, 0, 0},
            "shared pool accounts once for load and write dispatch");
    Require(fallback_queued.retained_supported && fallback_queued.pools[0].pending == 2 &&
                fallback_queued.pools[1].pending == 0 && !weak_refused.expired(),
            "fallback load pool retains the actual read and save");
    fallback.LoadPool.Enqueue([] {});
    Require(!fallback.InspectDispatchStorage(storage, registry), "reject foreign pending dispatch");
    Require(Inspect(fallback).unknown_jobs == 1 && !Inspect(fallback).retained_supported,
            "foreign queued callable is reported unsupported");
    fallback.CancelPending();
    Require(weak_refused.expired() && Inspect(fallback).pools[0].pending == 0,
            "cancellation destroys pending captures");
    cancel_gate.released.store(true);
    Require(fallback.WaitIdleFor(std::chrono::seconds(5)) && Inspect(fallback).supported &&
                fallback.CompletedLoadsEmpty() && fallback.CompletedSavesEmpty(),
            "cancelled jobs publish no results");

    const auto retired_jobs = fallback.InspectDispatchStorage(storage, registry);
    const auto drained_jobs = io.InspectDispatchStorage(storage, registry);
    Require(retired_jobs && drained_jobs && !retired_jobs->active && !drained_jobs->active &&
                !retired_jobs->callableBytes && !drained_jobs->callableBytes &&
                retired_jobs->admitted == std::array<size_t, 4>{} &&
                drained_jobs->admitted == std::array<size_t, 4>{},
            "cancelled and delivered queues retire all dispatch storage and credits");
    // Take weak references only after the storage measurements. No worker
    // or returned result should still share a counter with either queue.
    witnesses = {io.OutstandingLoads, io.OutstandingWrites, io.OutstandingFlagSaves, io.OutstandingIndexWarmups,
                 fallback.OutstandingLoads, fallback.OutstandingWrites, fallback.OutstandingFlagSaves,
                 fallback.OutstandingIndexWarmups};
    for (size_t i = 0; i < witnesses.size(); ++i)
    {
      const auto &counter = witnesses[i];
      Require(counter.use_count() == 1 && counter.lock()->load() == 0, "drained queue owns its idle counter alone");
      for (size_t j = 0; j < i; ++j)
        Require(counter.owner_before(witnesses[j]) || witnesses[j].owner_before(counter),
                "each queue and credit kind has a distinct owner");
    }
    if (delivery)
    {
      nlohmann::json result;
      result["dispatch"] = {{"pending", dispatch->pending}, {"admitted", dispatch->admitted},
          {"callable_bytes", dispatch->callableBytes}, {"active", dispatch->active},
          {"shared", shared_jobs->pending}, {"foreign_rejected", true},
          {"world_controls", true}, {"retired", true}};
      result["queued"] = Describe(queued);
      result["completed"] = Describe(completed);
      result["drained"] = Describe(drained);
      result["worker_stages"] = worker_stages;
      result["joined"] = CheckJoinedExecution(folder, coord, storage, registry);
      result["normal"] = CheckActiveCodecs(folder, coord, save_coord, storage, world, registry, false, true);
      result["shared"] = CheckActiveCodecs(folder, coord, save_coord, storage, world, registry, true, true);
      result["cancel"] = CheckJsonAndCancellation(folder, world, registry);
      result["status"] = "PASS_Q10_DELIVERY_OVERLAP";
      return result;
    }

    const auto pool_lifetime = CheckPoolLifetime(root / "shutdown", folder, coord, storage, registry);

    return {{"schema", "async-io-storage.v1"}, {"status", "PASS"},
            {"queued", Describe(queued)}, {"completed", Describe(completed)},
            {"drained", Describe(drained)}, {"fallback", Describe(fallback_queued)},
            {"unknown_scratch_controls", true}, {"returned_owner_retired", true},
            {"cancelled_pending_retired", true}, {"normal_shutdown_drained", true},
            {"worker_stages", worker_stages}, {"receipt_queue_capacity_refused", true},
            {"joined_execution", CheckJoinedExecution(folder, coord, storage, registry)},
            {"active_codec_execution", CheckActiveCodecs(folder, coord, save_coord, storage, world, registry, false)},
            {"active_codec_shared_pool", CheckActiveCodecs(folder, coord, save_coord, storage, world, registry, true)},
            {"load_credits", CheckLoadCredits(folder, coord, storage, registry)},
            {"index_warmup", CheckIndexWarmup(root / "index-warmup", registry)},
            {"disk_index_history", CheckDiskIndexHistory(root / "index-history")},
            {"binary_read_envelope", CheckBinaryReadEnvelope(root / "binary-read-envelope", registry)},
            {"json_cancelled", CheckJsonAndCancellation(folder, world, registry)},
            {"json_streaming", CheckStreamingJson(root / "json-streaming", registry)},
            {"legacy_synthetic_json", CheckLegacySyntheticJson(root / "legacy-synthetic-json")},
            {"terrain_save_snapshot_queue", CheckSaveSnapshotQueue(root / "save-snapshot-queue")},
            {"cleanup_result_storage", CheckCleanupResultStorage(root / "cleanup-metadata")},
            {"native_stdio", CheckNativeStdio(root)},
            {"pool_lifetime", pool_lifetime},
            {"active_worker_storage_complete", false}};
  }
};

nlohmann::json RunAsyncIoDeliveryProbe(const std::filesystem::path &root)
{
  return AsyncIoStorageProbe::Run(root, true);
}

nlohmann::json RunAsyncIoStorageProbe(const std::filesystem::path &root)
{
  return AsyncIoStorageProbe::Run(root);
}

nlohmann::json RunAsyncIoAdmissionSourceProbe(const std::filesystem::path &root,
                                            AsyncIoAdmissionQueryProbe query)
{
  return AsyncIoStorageProbe::RunAdmissionSource(root,query);
}
} // namespace cutum
