#pragma once

#include "Core/Memory/StbiAllocation.h"
#include "Test/InventoryIconServiceStorageFixture.h"
#include "Test/SharedContentPreviewStorageFixture.h"

namespace cutum::inventory_icon_codec_fixture
{
using gui_context_fixture::Require;
using inventory_icon_storage_fixture::ReadFile;
using shared_content_preview_fixture::Binding;
using Json = nlohmann::json;

struct Samples
{
  static constexpr size_t Count = static_cast<size_t>(InventoryIconIoPhase::Count);
  std::array<InventoryIconIoStorage, Count> rows{};
  std::array<size_t, Count> ordinaryLive{}, codecLive{};
  std::array<bool, Count> present{};
  std::shared_ptr<UStbiAllocationLedger> ledger;

  static void Observe(void *context, const InventoryIconIoStorage &row) noexcept
  {
    auto &self = *static_cast<Samples *>(context);
    const auto index = static_cast<size_t>(row.phase);
    self.rows[index] = row;
    self.present[index] = true;
    self.ordinaryLive[index] = observation::State.live;
    if (self.ledger)
      self.codecLive[index] = self.ledger->GetSnapshot().live_request_bytes;
  }

  const InventoryIconIoStorage &Check(InventoryIconIoPhase phase) const
  {
    const auto index = static_cast<size_t>(phase);
    Require(present[index] && rows[index].supported && rows[index].ordinaryBytes <= ordinaryLive[index] &&
                rows[index].codecBytes == codecLive[index],
            "icon source sample agrees with independent live observation");
    return rows[index];
  }
};

inline void CheckPixels(GLuint texture)
{
  UGlStateScope restore(kGlMaskIconFbo);
  const auto caller = icon_lifecycle_fixture::ReadBindings();
  std::array<unsigned char, icon_lifecycle_fixture::Bytes> rgba{};
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glPixelStorei(GL_PACK_ROW_LENGTH, 0);
  glPixelStorei(GL_PACK_SKIP_ROWS, 0);
  glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(caller[2]));
  glPixelStorei(GL_PACK_ALIGNMENT, caller[3]);
  glPixelStorei(GL_PACK_ROW_LENGTH, caller[4]);
  glPixelStorei(GL_PACK_SKIP_ROWS, caller[5]);
  glPixelStorei(GL_PACK_SKIP_PIXELS, caller[6]);
  for (size_t i = 0; i < rgba.size(); i += 4)
    Require(rgba[i] == 19 && rgba[i + 1] == 71 && rgba[i + 2] == 137 && rgba[i + 3] == 255,
            "decoded icon reaches GL with the original RGBA at every pixel");
}

struct EncodeWindow
{
  struct Row
  {
    InventoryIconStorage service{};
    InventoryIconIoStorage io{};
    size_t ordinary{}, codec{}, peak{};
    GLuint buffer{};
    bool live{};
  };
  std::array<Row, 2> rows{};
  size_t count{};
  UInventoryIconService *service{};
  UStbiAllocationLedger *ledger{};

  static void Observe(void *context, const InventoryIconIoStorage &io) noexcept
  {
    auto &sample = *static_cast<EncodeWindow *>(context);
    const auto index = sample.count++;
    if (index >= sample.rows.size() || io.phase != InventoryIconIoPhase::PngEncode)
      return;
    auto &row = sample.rows[index];
    row.io = io;
    row.service = sample.service->InspectOwnedStorage();
    row.buffer = sample.service->InspectReadbackStorage().first_buffer;
    row.live = glIsBuffer(row.buffer) == GL_TRUE;
    row.ordinary = observation::Snapshot().live;
    const auto codec = sample.ledger->GetSnapshot();
    row.codec = codec.live_request_bytes;
    row.peak = codec.peak_admitted_request_bytes;
  }
};

inline Json CheckEncodeWindow(const std::filesystem::path &root, GLuint smallTexture, bool refuse)
{
  constexpr size_t largeBytes = 512 * 512 * 4;
  constexpr size_t smallBytes = icon_lifecycle_fixture::Bytes;
  UGlTextureOwner large;
  {
    UGlStateScope restore(kGlMaskIconFbo);
    const UGlPixelUnpackScope unpack;
    GLuint texture{};
    glGenTextures(1, &texture);
    large = UGlTextureOwner(texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const std::vector<unsigned char> pixels(largeBytes, 97);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  }
  EncodeWindow window;
  const InventoryIconIoProbe probe{&window, EncodeWindow::Observe};
  const auto ledger = std::make_shared<UStbiAllocationLedger>();
  const auto blocked = std::make_shared<UStbiAllocationLedger>(SIZE_MAX, 0);
  const auto bindings = icon_lifecycle_fixture::ReadBindings();
  size_t remaining{};
  {
    observation::Scope scope;
    auto service = UInventoryIconService::Create();
    Require(service->Initialize(root), "initialize readback overlap service");
    window.service = service.get();
    window.ledger = ledger.get();
    const auto enqueue = [&](size_t i) {
      return service->StoreIconTexture("item", "icon-" + std::to_string(i), "", "frame",
          i ? icon_lifecycle_fixture::Size : 512, i ? smallTexture : large.Get());
    };
    for (size_t i = 0; i < 256; ++i)
      Require(enqueue(i), "fill mixed icon queue");
    Require(!enqueue(256), "reject extra readback");
    glFinish();
    const auto full = service->InspectOwnedStorage();
    const auto first = service->InspectReadbackStorage().first_buffer;
    Require(full.supported && full.jobs == 256 && full.packBufferBytes == largeBytes + 255 * smallBytes &&
            full.cpuBytes == observation::Snapshot().live, "queued service agrees with independent CPU requests");
    if (refuse)
    {
      UStbiAllocationScope reject(blocked);
      service->FlushManifest();
      const auto failed = blocked->GetSnapshot();
      const auto pending = service->InspectOwnedStorage();
      Require(failed.refusals == 2 && !failed.live_request_bytes && !failed.reserved_request_bytes &&
              !glIsBuffer(first) && pending.jobs == 254 && pending.packBufferBytes == 254 * smallBytes &&
              !pending.entries && !pending.dirty && service->GetStats().PngWriteFailures == 2 &&
              pending.cpuBytes == observation::Snapshot().live, "refused encodes retire two jobs without publication");
    }
    {
      UStbiAllocationScope codec(ledger);
      service->FlushManifest(&probe);
    }
    const auto done = ledger->GetSnapshot();
    Require(window.count == 2 && !done.live_request_bytes && !done.reserved_request_bytes &&
            !done.refusals && window.rows[0].buffer != window.rows[1].buffer,
            "two successful sequential encodes release scratch");
    remaining = refuse ? 252 : 254;
    for (size_t i = 0; i < 2; ++i)
    {
      const auto &r = window.rows[i];
      const auto bytes = !refuse && !i ? largeBytes : smallBytes;
      Require(r.live && !glIsBuffer(r.buffer) && r.service.supported && r.service.jobs == remaining + 2 - i &&
              r.service.entries == i && r.service.packBufferBytes == bytes + (r.service.jobs - 1) * smallBytes &&
              r.io.supported && r.io.ordinaryBytes >= bytes && r.codec == r.io.codecBytes &&
              r.codec > r.io.payloadBytes && r.io.payloadBytes && r.peak >= r.codec &&
              r.ordinary == r.service.cpuBytes + r.io.ordinaryBytes,
              "front pack, retained queue, CPU pixels and PNG output coexist once");
    }
    const auto pending = service->InspectOwnedStorage();
    Require(pending.jobs == remaining && pending.entries == 2 && pending.dirty &&
            pending.cpuBytes == observation::Snapshot().live && pending.packBufferBytes == remaining * smallBytes,
            "flush retains only pending work and staged manifest entries");
    const auto next = service->InspectReadbackStorage().first_buffer;
    service->CancelPendingItemReadbacks();
    Require(!glIsBuffer(next) && !service->InspectOwnedStorage().jobs &&
            icon_lifecycle_fixture::ReadBindings() == bindings && glGetError() == GL_NO_ERROR,
            "cancel releases remaining queue and restores GL state");
  }
  Require(!observation::Snapshot().live && !observation::Snapshot().blocks, "all observed service requests retired");
  Json rows = Json::array();
  for (const auto &r : window.rows)
    rows.push_back({{"jobs", r.service.jobs}, {"pack_bytes", r.service.packBufferBytes},
                    {"service_bytes", r.service.cpuBytes}, {"pixel_and_path_bytes", r.io.ordinaryBytes},
                    {"ordinary_live", r.ordinary}, {"codec_live", r.codec}, {"published_bytes", r.io.payloadBytes},
                    {"codec_peak_to_date", r.peak}});
  return {{"callbacks", rows}, {"refusals", blocked->GetSnapshot().refusals}, {"remaining", remaining}};
}

inline Json Run(const std::filesystem::path &report)
{
  auto root = report;
  root += ".icon-codecs";
  Require(std::filesystem::create_directory(root), "make isolated icon codec directory");
  const auto manifestPath = root / "manifest.json";
  UInventoryIconService service;
  Require(service.Initialize(root), "initialize real codec fixture cache");
  const auto source = icon_lifecycle_fixture::MakeTexture();
  constexpr int size = icon_lifecycle_fixture::Size;
  const std::string kind = "block", id(45, 'b'), variant(35, 'v'), fingerprint(55, 'f');
  {
    auto limits = UInventoryIconService::Create();
    Require(limits->Initialize(root / "limits"), "icon admission owner");
    const auto queue = [&](size_t length) {
      return limits->StoreIconTexture("item", std::string(length, 'i'), "", fingerprint, size, source.Get());
    };
    Require(!queue(225) && !limits->InspectReadbackStorage().jobs && queue(224) &&
                limits->InspectReadbackStorage().jobs == 1, "icon filename budget includes temporary suffix");
    limits->CancelPendingItemReadbacks();
    Require(!limits->InspectReadbackStorage().jobs && queue(224), "cancel releases path and permits retry");
    limits->CancelPendingItemReadbacks();
    UGlStateScope restore(kGlMaskIconFbo);
    const UGlPixelUnpackScope unpack;
    GLuint texture{};
    glGenTextures(1, &texture);
    UGlTextureOwner oversized(texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 513, 513, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    Require(glGetError() == GL_NO_ERROR &&
                !limits->StoreIconTexture(kind, id, variant, fingerprint, 513, texture) &&
                !limits->InspectOwnedStorage().entries, "synchronous icon side limit");
  }
  Samples writes, reads;
  writes.ledger = std::make_shared<UStbiAllocationLedger>();
  const InventoryIconIoProbe writeProbe{&writes, Samples::Observe};
  const InventoryIconIoProbe readProbe{&reads, Samples::Observe};
  const auto store = [&] (const InventoryIconIoProbe *probe = nullptr)
  {
    return service.StoreIconTexture(kind, id, variant, fingerprint, size, source.Get(), probe);
  };
  std::size_t writePeak = 0;
  {
    observation::Scope observed;
    {
      UStbiAllocationScope codec(writes.ledger);
      Require(store(&writeProbe), "encode and stage a real PNG");
    }
    Require(!writes.ledger->GetSnapshot().live_request_bytes, "all writer requests retire after file publication");
    service.FlushManifest(&writeProbe);
    writePeak = observation::State.peak;
    // Drop the observed retained manifest row before the next observation.
    service.InvalidateAll();
    Require(!observation::State.live && !observation::State.blocks, "write fixture retires observed CPU allocations");
  }
  const auto encoded = writes.Check(InventoryIconIoPhase::PngEncode);
  const auto writing = writes.Check(InventoryIconIoPhase::ManifestWrite);
  const auto writingFile = writes.Check(InventoryIconIoPhase::ManifestFile);
  const auto liveAt = [&](InventoryIconIoPhase phase) { return writes.ordinaryLive[static_cast<size_t>(phase)]; };
  Require(encoded.codecBytes > encoded.payloadBytes && encoded.ordinaryBytes >= icon_lifecycle_fixture::Bytes &&
              liveAt(InventoryIconIoPhase::ManifestFile) < liveAt(InventoryIconIoPhase::ManifestWrite) &&
              writing.payloadBytes == writingFile.payloadBytes && writing.ordinaryBytes <= writePeak,
          "writer output overlaps real input and the manifest DOM retires before opening output");
  Require(store(), "repopulate the same PNG and manifest for reload checks");
  service.FlushManifest();
  const auto manifest = ReadFile(manifestPath);
  const auto metadata = Json::parse(manifest);
  const auto &entry = metadata.at("entries").at(UInventoryIconService::BuildCacheKey(kind, id, variant));
  const auto pngPath = root / entry.at("file").get<std::string>();
  const auto png = ReadFile(pngPath);
  const auto encode = writes.ledger->GetSnapshot();
  Require(encode.allocation_attempts > 0 && encode.peak_admitted_request_bytes >= encoded.codecBytes &&
              png.size() == encoded.payloadBytes && manifest.size() == writing.payloadBytes,
          "persisted file extents match the live codec fields");

  for (std::size_t cutoff = 0; cutoff < encode.allocation_attempts; ++cutoff)
  {
    auto ledger = std::make_shared<UStbiAllocationLedger>(SIZE_MAX, cutoff);
    bool refused = false;
    {
      UStbiAllocationScope codec(ledger);
      refused = !store();
    }
    const auto failure = ledger->GetSnapshot();
    Require(refused && failure.refusals, "encoder allocation refusal reaches its caller");
    Require(!failure.live_request_bytes && !failure.reserved_request_bytes,
            "encoder allocation refusal retires scratch");
    Require(!service.InspectOwnedStorage().dirty, "encoder allocation refusal preserves manifest state");
    Require(ReadFile(pngPath) == png && ReadFile(manifestPath) == manifest,
            "encoder allocation refusal preserves published bytes");
  }
  Require(store(), "normal PNG encode recovers after allocation refusal");
  service.FlushManifest();

  std::size_t parsePeak = 0;
  {
    observation::Scope observed;
    {
      UInventoryIconService reloaded;
      Require(reloaded.Initialize(root, &readProbe), "parse actual icon manifest");
      parsePeak = observation::State.peak;
    }
    Require(!observation::State.live && !observation::State.blocks, "parser and staged manifest allocations retire");
  }
  const auto parsed = reads.Check(InventoryIconIoPhase::ManifestRead);
  Require(parsed.parserUpper > 0 && parsed.payloadBytes == manifest.size() &&
              parsePeak <= parsed.parserUpper + parsed.ordinaryBytes,
          "actual manifest parser model and retained candidate cover the observed CPU peak");

  const std::array<GLenum, 5> unpackKeys{GL_PIXEL_UNPACK_BUFFER_BINDING, GL_UNPACK_ALIGNMENT,
      GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS};
  const auto unpackState = [&]
  {
    std::array<GLint, 5> state{};
    for (size_t i = 0; i < state.size(); ++i)
      state[i] = Binding(unpackKeys[i]);
    return state;
  };
  const auto original = unpackState();
  GLuint unpack = 0;
  glGenBuffers(1, &unpack);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
  glBufferData(GL_PIXEL_UNPACK_BUFFER, 4, nullptr, GL_STATIC_DRAW);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 32);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 2);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 3);
  const auto caller = unpackState();
  const auto boundTexture = Binding(GL_TEXTURE_BINDING_2D);
  reads.ledger = std::make_shared<UStbiAllocationLedger>();
  GLuint loaded = 0;
  {
    observation::Scope observed;
    UStbiAllocationScope codec(reads.ledger);
    Require(service.TryLoadIconTexture(kind, id, variant, fingerprint, size, loaded, &readProbe) &&
                !observation::State.live && !observation::State.blocks, "actual decoder uploads and retires all ordinary scratch");
  }
  UGlTextureOwner reloadedTexture(loaded);
  const auto decoded = reads.Check(InventoryIconIoPhase::PngDecode);
  const auto decode = reads.ledger->GetSnapshot();
  Require(decoded.ordinaryBytes == reads.ordinaryLive[static_cast<size_t>(InventoryIconIoPhase::PngDecode)] &&
              decoded.payloadBytes == icon_lifecycle_fixture::Bytes && !decode.live_request_bytes &&
              decode.peak_admitted_request_bytes >= decoded.codecBytes && unpackState() == caller &&
              Binding(GL_TEXTURE_BINDING_2D) == boundTexture && glGetError() == GL_NO_ERROR,
          "PNG upload borrows decoded pixels directly and restores caller unpack state");
  CheckPixels(reloadedTexture.Get());
  GLuint wrongSize = 5;
  Require(!service.TryLoadIconTexture(kind, id, variant, fingerprint, size * 2, wrongSize) && !wrongSize &&
              unpackState() == caller, "mismatched dimensions miss before creating a texture");

  for (std::size_t cutoff = 0; cutoff < decode.allocation_attempts; ++cutoff)
  {
    const auto ledger = std::make_shared<UStbiAllocationLedger>(SIZE_MAX, cutoff);
    GLuint result = 0;
    {
      UStbiAllocationScope codec(ledger);
      (void)service.TryLoadIconTexture(kind, id, variant, fingerprint, size, result);
    }
    const UGlTextureOwner image(result);
    const auto counts = ledger->GetSnapshot();
    Require(counts.refusals && !counts.live_request_bytes && !counts.reserved_request_bytes &&
                unpackState() == caller && Binding(GL_TEXTURE_BINDING_2D) == boundTexture,
            "every decoder refusal retires its temporary requests and preserves caller state");
    if (image.Get())
      CheckPixels(image.Get());
  }
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(original[0]));
  glDeleteBuffers(1, &unpack);
  for (size_t i = 1; i < unpackKeys.size(); ++i)
    glPixelStorei(unpackKeys[i], original[i]);

  return {{"status", "PASS"}, {"token_bytes", 228}, {"side_limit", 512}, {"full_queue", CheckEncodeWindow(root / "full", source.Get(), false)},
          {"after_refusal", CheckEncodeWindow(root / "retry", source.Get(), true)},
          {"manifest_parser_upper", parsed.parserUpper}, {"manifest_parse_peak", parsePeak},
          {"manifest_write_bytes", writing.ordinaryBytes}, {"manifest_file_bytes", writingFile.ordinaryBytes},
          {"encoded_request_bytes", encoded.codecBytes}, {"encode_peak_bytes", encode.peak_admitted_request_bytes},
          {"encoded_bytes", encoded.payloadBytes}, {"decoded_request_bytes", decoded.codecBytes},
          {"decode_peak_bytes", decode.peak_admitted_request_bytes}, {"encode_refusals", encode.allocation_attempts},
          {"decode_refusals", decode.allocation_attempts}, {"direct_rgba_upload", true},
          {"preserved_published_files", true}, {"unpack_state_restored", true}};
}
} // namespace cutum::inventory_icon_codec_fixture
