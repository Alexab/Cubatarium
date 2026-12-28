#pragma once

#include "Diagnostics/MemoryAccounting/VisualFilesystemSource.h"
#include "Core/Memory/VisualDecodePermit.h"
#include "Diagnostics/MemoryAccounting/VisualLoaderSource.h"
#include "Items/ItemSceneCursor.h"
#include <atomic>
#include <chrono>
#include <exception>
#include <thread>
#include "Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonLoader.h"
#include "Creatures/Visual/Gltf/CreatureGltfLoader.h"
#include "Test/SharedVisualSourceStorageFixture.h"

namespace cutum::shared_visual_source_fixture
{

inline Json CheckVisualFilesystemSource(const std::filesystem::path &report)
{
  if (!StlSourceStorage::SupportedProfile())
    return {{"status", "UNSUPPORTED"}};
#if defined(_WIN32) && defined(_MSC_VER)
  auto folder = std::filesystem::absolute(report);
  folder += L".visual-paths";
  Require(std::filesystem::create_directory(folder), "create isolated filesystem path input");
  const auto shortFile = folder / L"short";
  const auto longFile = folder / (std::wstring(110, L'n') + L".png");
  std::ofstream(shortFile).put('a');
  std::ofstream(longFile).put('b');
  auto longFolder = std::filesystem::path(L"\\\\?\\" + folder.native());
  for (int i = 0; i < 4; ++i)
  {
    longFolder /= std::wstring(72, static_cast<wchar_t>(L'a' + i));
    Require(std::filesystem::create_directory(longFolder), "create extended-length directory path");
  }
  Require(longFolder.native().size() > 260, "exercise the native path query resize");
  const auto missing = longFolder / L"missing" / L"another" / L"unavailable";
  const auto unicode = folder / L"\u00e9" / L".." / L"\u03b1";
  std::wstring manyTokens;
  for (int i = 0; i < 440; ++i)
    manyTokens += L"a/./b/../";
  const std::filesystem::path lexical(manyTokens);
  const auto relativeInput = folder / L"resource" / std::wstring(200, L'z');
  const auto relativeBase = folder / L"other" / L"nested";
  Json cases = Json::array();
  const auto check = [&](const char *name, VisualFilesystemOp operation, const auto &input,
                         size_t baseUnits, auto run, const auto &expected) {
    const auto bound = BoundVisualFilesystemSource(operation, input.native().size(), baseUnits);
    Require(bound.supported && !bound.overflow, "recognize the pinned filesystem request domain");
    observation::Counts recorded;
    {
      observation::Scope observe;
      {
        const auto actual = run();
        recorded = observation::Snapshot();
        Require(actual == expected, "observed visual path operation preserves the standard-library result");
      }
      const auto retired = observation::Snapshot();
      Require(!retired.live && !retired.blocks && recorded.peak && recorded.peak <= bound.requested,
              "filesystem requests fit the operation bound and retire after use");
    }
    for (size_t i = 0; i < recorded.attempts; ++i)
    {
      observation::Scope refuse(i);
      bool failed = false;
      try { (void)run(); }
      catch (const std::bad_alloc &) { failed = true; }
      const auto retired = observation::Snapshot();
      Require(failed && retired.refusals && !retired.live && !retired.blocks,
              "filesystem allocation refusal releases the admitted request prefix");
    }
    cases.push_back({{"name", name}, {"input_units", input.native().size()}, {"base_units", baseUnits},
        {"ordinary_peak", recorded.peak}, {"ordinary_upper", bound.requested},
        {"refusal_prefixes", recorded.attempts}, {"matches_std", true}, {"retired", true}});
  };
  check("absolute_long", VisualFilesystemOp::Absolute, longFolder, 0,
        [&] { return VisualAbsolute(longFolder); }, std::filesystem::absolute(longFolder));
  check("canonical_long", VisualFilesystemOp::WeakCanonical, longFolder, 0,
        [&] { return VisualWeakCanonical(longFolder); }, std::filesystem::weakly_canonical(longFolder));
  check("canonical_missing_suffix", VisualFilesystemOp::WeakCanonical, missing, 0,
        [&] { return VisualWeakCanonical(missing); }, std::filesystem::weakly_canonical(missing));
  check("lexical_many_tokens", VisualFilesystemOp::LexicalNormal, lexical, 0,
        [&] { return VisualLexicalNormal(lexical); }, lexical.lexically_normal());
  check("lexical_unicode", VisualFilesystemOp::LexicalNormal, unicode, 0,
        [&] { return VisualLexicalNormal(unicode); }, unicode.lexically_normal());
  check("lexical_relative", VisualFilesystemOp::LexicalRelative, relativeInput, relativeBase.native().size(),
        [&] { return VisualLexicalRelative(relativeInput, relativeBase); }, relativeInput.lexically_relative(relativeBase));
  check("generic_string", VisualFilesystemOp::GenericString, longFile, 0,
        [&] { return VisualGenericString(longFile); }, longFile.generic_string());
  check("native_string", VisualFilesystemOp::NativeString, longFile, 0,
        [&] { return VisualNativeString(longFile); }, longFile.string());
  const auto handles = [] {
    DWORD count{};
    Require(GetProcessHandleCount(GetCurrentProcess(), &count) != 0, "observe directory search handle retirement");
    return count;
  };
  const auto prior = handles();
  check("flat_directory", VisualFilesystemOp::FlatScan, folder, 0, [&] {
    size_t files = 0;
    VisualFilesystemSource source(VisualFilesystemOp::FlatScan, folder.native().size());
    for (const auto &entry : std::filesystem::directory_iterator(folder))
    {
      source.Output(entry.path().native());
      files += entry.is_regular_file();
    }
    source.Finish();
    return files;
  }, size_t{2});
  const auto overflow = BoundVisualFilesystemSource(VisualFilesystemOp::WeakCanonical, SIZE_MAX);
  Require(overflow.overflow && !overflow.supported && handles() == prior,
          "filesystem arithmetic refuses overflow and directory cases retire search handles");
  return {{"status", "PASS"}, {"cases", std::move(cases)},
          {"handles_restored", true}, {"overflow_rejected", true}};
#else
  (void)report;
  return {{"status", "UNSUPPORTED"}};
#endif
}

inline Json CheckItemSceneTraversal()
{
  constexpr size_t depth = 4096;
  auto nodes = Json::array();
  for (size_t i = 0; i < depth + 2; ++i)
  {
    Json node{{"id", i}};
    if (i == 0)
      node["children"] = {1, depth};
    else if (i + 1 < depth)
      node["children"] = {i + 1};
    nodes.push_back(std::move(node));
  }
  const auto roots = Json::array({0, depth + 1});
  ItemSceneTraversalStorage sample;
  size_t attempts = 0;
  {
    observation::Scope observed;
    {
      ItemSceneCursor cursor(nodes, roots);
      size_t index = 0;
      while (const auto step = cursor.Next())
      {
        const int expectedParent = index == 0 || index == depth + 1 ?
            -1 : index == depth ? 0 : static_cast<int>(index - 1);
        Require(step->Node->at("id").get<size_t>() == index && step->Parent == expectedParent,
                "iterative traversal keeps sibling order and emitted parent indices");
        ++index;
      }
      sample = cursor.InspectStorage();
      const auto requests = observation::Snapshot();
      attempts = requests.attempts;
      Require(index == nodes.size() && sample.visited == index && sample.maxDepth == depth &&
                  sample.supported && sample.peakRequested == requests.peak &&
                  sample.peakRequested == sample.visitedRequested + sample.frameGrowthRequested,
              "the recorded bitmap and frame growth peak match real allocation requests");
    }
    Require(!observation::Snapshot().live && !observation::Snapshot().blocks,
            "retire traversal backing at the end of the scene");
  }
  for (size_t i = 0; i < attempts; ++i)
  {
    observation::Scope refused(i);
    bool failed = false;
    try
    {
      ItemSceneCursor cursor(nodes, roots);
      while (cursor.Next()) {}
    }
    catch (const std::bad_alloc &) { failed = true; }
    Require(failed && !observation::Snapshot().live && !observation::Snapshot().blocks,
            "every allocation refusal retires its admitted scene frames and bitmap");
  }
  return {{"status", "PASS"}, {"nodes", sample.nodes}, {"visited", sample.visited},
          {"max_depth", sample.maxDepth}, {"frame_capacity", sample.frameCapacity},
          {"visited_requested", sample.visitedRequested}, {"frame_growth_requested", sample.frameGrowthRequested},
          {"peak_requested", sample.peakRequested}, {"refusal_prefixes", attempts},
          {"inline_cursor_bytes", sizeof(ItemSceneCursor)}};
}

inline Json CheckVisualFileBuffers(const std::filesystem::path &report)
{
  auto folder = report;
  folder += ".visual-files";
  Require(std::filesystem::create_directory(folder), "create isolated file-buffer input");
  const auto model = folder / "buffered.json";
  const auto broken = folder / "malformed.json";
  const auto binary = folder / "mesh.bin";
  constexpr size_t buffer = VisualModelInputFile::BufferBytes;
  const std::string payload(buffer * 2 + 17, 'v');
  {
    std::ofstream out(model, std::ios::binary);
    out << "{\r\n  \"payload\": \"" << payload << "\"\r\n}\r\n";
    Require(bool(out), "write a model spanning multiple text refills");
  }
  {
    std::ofstream out(broken, std::ios::binary);
    out << "{\"payload\":[0,";
    Require(bool(out), "write an incomplete model");
  }
  {
    std::ofstream out(binary, std::ios::binary);
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    Require(bool(out), "write a buffer spanning multiple binary refills");
  }

  const auto before = GetVisualFileBuffers();
  VisualLoaderSource source(VisualLoaderKind::Rigid);
  {
    VisualModelInputFile one(model, source);
    VisualModelInputFile two(binary, source, std::ios::binary);
    const auto both = GetVisualFileBuffers();
    Require(one && two && both.active == before.active + 2 &&
                both.activeBufferBytes == before.activeBufferBytes + 2 * buffer &&
                both.peakBufferBytes >= both.activeBufferBytes &&
                both.configured == before.configured + 2,
            "both open streams simultaneously use their own fixed buffer");
    Require(one.Stream().get() == '{' && two.Stream().get() == 'v',
            "attached streams return the original contents");
    Require(one.Close() && one.Close(), "explicit retirement is idempotent");
    const auto second = GetVisualFileBuffers();
    Require(second.active == before.active + 1 &&
                second.activeBufferBytes == before.activeBufferBytes + buffer &&
                second.closed == before.closed + 1,
            "the remaining stream keeps exactly one attached buffer");
  }
  bool rejected = false;
  try { source.ReadDocument(broken, CatalogJsonKind::Definitions); }
  catch (const nlohmann::json::exception &) { rejected = true; }
  const auto afterError = GetVisualFileBuffers();
  Require(rejected && afterError.active == before.active &&
              afterError.closed == before.closed + 3,
          "a parser exception closes its input stream");

  auto document = source.ReadDocument(model, CatalogJsonKind::Definitions);
  Require(document && document->at("payload") == payload,
          "the same reader decodes complete CRLF text across buffer boundaries");
  auto bytes = ReadVisualModelBuffer(binary, source, payload.size());
  Require(bytes && bytes->size() == payload.size() &&
              std::equal(bytes->begin(), bytes->end(), payload.begin()),
          "bulk binary read keeps all bytes at the declared extent");
  Require(!ReadVisualModelBuffer(binary, source, payload.size() - 1),
          "a size mismatch retires the stream without returning a candidate");
  Require(!source.ReadDocument(folder / "absent.json", CatalogJsonKind::Definitions),
          "missing input retains the recoverable open result");
  const auto after = GetVisualFileBuffers();
  Require(after.active == before.active && after.activeBufferBytes == before.activeBufferBytes &&
              after.opened == before.opened + 6 && after.configured == before.configured + 6 &&
              after.closed == before.closed + 6 && after.fallback == before.fallback &&
              after.closeFailures == before.closeFailures,
          "success, exception, extent mismatch and open refusal leave no active file buffer");
  return {{"status", "PASS"}, {"bytes_per_stream", buffer},
          {"simultaneous_buffer_bytes", 2 * buffer}, {"opened_and_retired", size_t(6)},
          {"crlf_and_binary_bytes", payload.size()}, {"inline_file_owner_bytes", sizeof(VisualModelInputFile)}};
}

inline Json CheckSkeletonMeshConstruction()
{
  creature_item_icon_fixture::PlatformFixture platform;
  const auto path = IUPlatformPaths::Current().AssetRoot() / "models/creatures/human/geometry.geo.json";
  const auto original = CreatureBoneSkeletonLoader::LoadFromFile(path.string(), {});
  Require(original && !original->bones.empty() && !original->boneIndexByName.empty(),
          "load the real human skeleton for both assembly paths");
  const auto reference = BoneSkeletonCubeMeshBuilder::BuildMeshAsset(*original);
  size_t copiedPeak = 0;
  {
    observation::Scope observed;
    {
      const auto copied = BoneSkeletonCubeMeshBuilder::BuildMeshAsset(*original);
      copiedPeak = observation::Snapshot().peak;
      Require(copied.boneMeshes.size() == reference.boneMeshes.size(),
              "borrowed builder retains the full skeleton");
    }
    Require(!observation::Snapshot().live, "borrowed assembly releases its requests");
  }
  auto staging = original;
  const auto *bones = staging->bones.data();
  const auto *indexEntry = &*staging->boneIndexByName.begin();
  size_t attempts = 0, movedPeak = 0;
  SkeletonMeshBuildStorage sample;
  {
    observation::Scope observed;
    auto asset = BoneSkeletonCubeMeshBuilder::BuildSharedMeshAsset(std::move(*staging), &sample);
    const auto live = observation::Snapshot();
    attempts = live.attempts;
    movedPeak = live.peak;
    Require(sample.supported && live.live == sample.requestedBytes &&
                movedPeak == sample.requestedBytes && movedPeak < copiedPeak,
            "moved assembly and its empty index match independent observed requests");
    Require(asset->geometry.bones.data() == bones &&
                &*asset->geometry.boneIndexByName.begin() == indexEntry &&
                asset->boneMeshes.size() == reference.boneMeshes.size(),
            "production assembly uses the original geometry and index storage");
    for (size_t i = 0; i < asset->boneMeshes.size(); ++i)
    {
      const auto &expected = reference.boneMeshes[i];
      const auto &output = asset->boneMeshes[i];
      Require(output.boneName == expected.boneName && output.cubes.size() == expected.cubes.size(),
              "bone order and cuboids are preserved");
      for (size_t j = 0; j < output.cubes.size(); ++j)
      {
        const auto &a = output.cubes[j];
        const auto &b = expected.cubes[j];
        Require(a.indices == b.indices && a.interleavedPosUv == b.interleavedPosUv &&
                    a.restLocalMatrix == b.restLocalMatrix && a.GpuHash == b.GpuHash,
                "moved mesh matches positions, UVs, indices, matrices and hash");
      }
    }
    staging.reset();
    Require(observation::Snapshot().live == sample.controlBytes + sample.meshBytes,
            "retiring the moved-from skeleton releases its empty index before publication");
    asset.reset();
    Require(!observation::Snapshot().live, "moved assembly releases all new requests");
  }
  for (size_t i = 0; i < attempts; ++i)
  {
    auto candidate = original;
    observation::Scope refused(i);
    bool failed = false;
    try { BoneSkeletonCubeMeshBuilder::BuildSharedMeshAsset(std::move(*candidate)); }
    catch (const std::bad_alloc &) { failed = true; }
    candidate.reset();
    Require(failed && !observation::Snapshot().live && !observation::Snapshot().blocks,
            "each refused mesh assembly releases its provisional buffers");
  }
  return {{"status", "PASS"}, {"borrowed_peak_requested", copiedPeak},
          {"moved_peak_requested", movedPeak}, {"mesh_requested", sample.meshBytes},
          {"control_requested", sample.controlBytes}, {"empty_index_requested", sample.emptyIndexBytes},
          {"explicit_cube_arrays", sample.explicitScratchBytes}, {"bones", sample.bones},
          {"cubes", sample.cubes}, {"refusal_prefixes", attempts}};
}

// A controlled overlap, independent of the catalog mutex and GL scheduling.
struct ItemOverlap
{
  std::atomic<bool> start{}, held{}, resume{}, done{};
  size_t target{};
  static inline thread_local ItemOverlap *current{};

  static void Pause(size_t live) noexcept
  {
    auto &gate = *current;
    if (live != gate.target)
      return;
    observation::AfterRequest = nullptr;
    gate.held.store(true);
    while (!gate.resume.load())
      std::this_thread::yield();
  }
};

// Pause only the worker, after its large binary read and before publication.
// The main thread can then exercise another cache miss against the same key.
struct GltfWindow
{
  std::atomic<bool> start{}, held{}, resume{}, done{};
  bool sawBinary{};
  size_t extent{};
  static inline thread_local GltfWindow *current{};

  static void Pause(size_t live) noexcept
  {
    auto &gate = *current;
    if (live < gate.extent) return;
    if (!gate.sawBinary)
    {
      gate.sawBinary = true;
      return;
    }
    if (GetVisualFileBuffers().active) return;
    observation::AfterRequest = nullptr;
    gate.held.store(true);
    while (!gate.resume.load()) std::this_thread::yield();
  }
};

template<class WriteBinary>
Json CheckGltfPublication(const std::filesystem::path &model, size_t extent, WriteBinary writeBinary,
                          const std::filesystem::path &itemPath)
{
  const auto sources = [] {
    return GetVisualLoaderSources()[static_cast<size_t>(VisualLoaderKind::Gltf)];
  };
  Json rows = Json::array();
  auto &cache = CreatureGltfCache::Instance();
  cache.Clear();
  writeBinary(3);
  const auto initial = sources();
  Require(!cache.LoadFromPath(model) && !cache.LoadFromPath(model) &&
          sources().attempts == initial.attempts + 1 && cache.InspectOwnedStorage().negative == 1,
          "negative-only glTF entry suppresses repeated loads");
  cache.Clear();
  // Keep the reusable hash buckets outside the measurement epoch.
  writeBinary(2);
  Require(bool(cache.LoadFromPath(model)), "warm glTF entry table");
  cache.Clear();
  for (const std::string mode : {"late_success", "late_failure", "both_valid", "clear"})
  {
    GltfWindow gate;
    gate.extent = extent;
    std::shared_ptr<CreatureGltfMeshAsset> workerModel;
    std::exception_ptr workerError;
    std::thread worker([&] {
      while (!gate.start.load()) std::this_thread::yield();
      GltfWindow::current = &gate;
      observation::AfterRequest = &GltfWindow::Pause;
      try { workerModel = cache.LoadFromPath(model); }
      catch (...) { workerError = std::current_exception(); }
      observation::AfterRequest = nullptr;
      GltfWindow::current = nullptr;
      gate.done.store(true);
    });
    size_t peak{}, returned{};
    {
      observation::Scope observed;
      try
      {
        writeBinary(2);
        auto old = cache.LoadFromPath(model);
        Require(old && old->primitives.size() == 1, "retain a prior glTF generation");
        cache.Clear();
        writeBinary(mode == "late_failure" ? 3 : 2);
        const auto before = sources();
        gate.start.store(true);
        while (!gate.held.load() && !gate.done.load()) std::this_thread::yield();
        Require(gate.held.load() && sources().active == before.active + 1 &&
                !GetVisualFileBuffers().active, "glTF worker has closed the binary input");
        if (mode == "clear") cache.Clear();
        const bool siblingValid = mode != "late_success" && mode != "clear";
        writeBinary(siblingValid ? 2 : 3);
        auto sibling = cache.LoadFromPath(model);
        Require(bool(sibling) == siblingValid, "controlled sibling glTF outcome");
        peak = observation::Snapshot().peak;
        Require(peak >= 2 * extent && sources().active == before.active + 1,
                "two binary inputs overlap with one retained predecessor");
        constexpr auto gltf = static_cast<size_t>(VisualLoaderKind::Gltf);
        Require(sources().overlappingStarts[gltf] == before.overlappingStarts[gltf] + 1,
                "second glTF entry sees the first active");
        if (mode == "both_valid")
        {
          constexpr auto item = static_cast<size_t>(VisualLoaderKind::Item);
          const auto prior = GetVisualLoaderSources()[item];
          Require(bool(LoadItemRenderAsset(itemPath, true)), "load bucket alongside pending glTF");
          const auto now = GetVisualLoaderSources()[item];
          Require(now.overlappingStarts[gltf] == prior.overlappingStarts[gltf] + 1 &&
                  now.peakTotal >= 2 && now.active == prior.active,
                  "mixed loader overlap recorded at entry, even after the inner load retires");
        }
        gate.resume.store(true);
        worker.join();
        if (workerError) std::rethrow_exception(workerError);
        const auto after = sources();
        const auto snapshot = cache.InspectOwnedStorage();
        Require(after.active == before.active && after.attempts == before.attempts + 2 &&
                after.completed == before.completed + (mode == "both_valid" ? 2 : 1) &&
                snapshot.supported, "two controlled glTF decodes complete");
        auto hit = cache.LoadFromPath(model);
        if (mode == "clear")
          Require(!hit && !workerModel && !snapshot.live && snapshot.negative == 1,
                  "old generation cannot replace the new generation's negative result");
        else
          Require(hit && workerModel == hit && old != hit && (!sibling || sibling == hit) &&
                  snapshot.live == 1 && !snapshot.negative, "one shared current mesh");
        Require(sources().attempts == after.attempts, "cache hit needs no extra decode");
        returned = observation::Snapshot().live;
        cache.Clear();
        workerModel.reset();
      }
      catch (...)
      {
        gate.start.store(true);
        gate.resume.store(true);
        if (worker.joinable()) worker.join();
        throw;
      }
      Require(!observation::Snapshot().live && !observation::Snapshot().blocks,
              "all glTF publications and dynamic entries retire");
    }
    rows.push_back({{"mode", mode}, {"peak", peak}, {"returned", returned}});
  }
  writeBinary(3);
  return rows;
}

inline Json CheckItemOverlap(const std::filesystem::path &path, size_t peak, size_t retained)
{
  ItemOverlap gate;
  gate.target = retained + peak;
  std::shared_ptr<ItemRenderAsset> workerModel;
  const auto index = static_cast<size_t>(VisualLoaderKind::Item);
  const auto before = GetVisualLoaderSources()[index];
  std::thread worker([&] {
    while (!gate.start.load())
      std::this_thread::yield();
    ItemOverlap::current = &gate;
    observation::AfterRequest = &ItemOverlap::Pause;
    try { workerModel = LoadItemRenderAsset(path, true); }
    catch (...) { workerModel.reset(); }
    observation::AfterRequest = nullptr;
    ItemOverlap::current = nullptr;
    gate.done.store(true);
  });
  size_t combined{};
  {
    observation::Scope observed;
    std::shared_ptr<ItemRenderAsset> first, second;
    try
    {
      first = LoadItemRenderAsset(path);
      Require(first && observation::Snapshot().live == retained, "one retained item");
      gate.start.store(true);
      while (!gate.held.load() && !gate.done.load())
        std::this_thread::yield();
      Require(gate.held.load() && observation::Snapshot().live == gate.target &&
                  GetVisualLoaderSources()[index].active == before.active + 1,
              "first preview suspended at its live decode peak");
      second = LoadItemRenderAsset(path, true);
      const auto during = GetVisualLoaderSources()[index];
      const auto counts = observation::Snapshot();
      combined = counts.peak;
      Require(second && during.active == before.active + 1 &&
                  during.completed == before.completed + 2 && during.peakActive >= before.active + 2 &&
                  counts.live == gate.target + retained && combined == retained + 2 * peak,
              "second preview completes inside the first decode with one retained model");
    }
    catch (...)
    {
      gate.start.store(true);
      gate.resume.store(true);
      worker.join();
      workerModel.reset();
      throw;
    }
    gate.resume.store(true);
    worker.join();
    const auto after = GetVisualLoaderSources()[index];
    Require(workerModel && after.active == before.active && after.completed == before.completed + 3 &&
                observation::Snapshot().live == 3 * retained && observation::Snapshot().peak == combined,
            "three independent returned item models");
    first.reset();
    Require(observation::Snapshot().live == 2 * retained, "retire initial item");
    workerModel.reset();
    Require(observation::Snapshot().live == retained, "retire worker item");
    second.reset();
    Require(!observation::Snapshot().live && !observation::Snapshot().blocks, "all item requests retired");
  }
  return {{"retained", retained}, {"single_peak", peak}, {"combined_peak", combined},
          {"returned", 3 * retained}, {"retired", true}};
}

inline Json CheckDecodeAdmission(const std::string &model, size_t extent, const std::filesystem::path &item)
{
  using Permit = VisualDecodePermit;
  std::array<std::optional<Permit>, Permit::Limit> held;
  for (auto &slot : held)
    slot.emplace();
  const auto opened = GetVisualFileBuffers().opened;
  const auto wait = [](auto ready) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ready() && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    return ready();
  };
  GltfWindow gate;
  gate.extent = extent;
  bool loaded{}, failed{};
  std::optional<observation::Scope> observed(std::in_place);
  std::thread first, second;
  const auto finish = [&] {
    gate.resume.store(true);
    for (auto &slot : held)
      slot.reset();
    if (first.joinable()) first.join();
    if (second.joinable()) second.join();
  };
  try
  {
    first = std::thread([&] {
      GltfWindow::current = &gate;
      observation::AfterRequest = &GltfWindow::Pause;
      try { loaded = bool(CreatureGltfLoader::LoadFromFile(model)); }
      catch (...) { loaded = false; }
      observation::AfterRequest = nullptr;
      GltfWindow::current = nullptr;
    });
    Require(wait([] { return Permit::Inspect().waiting == 1; }), "glTF waits at the shared limit");
    second = std::thread([&] {
      try { LoadItemRenderAsset(model + ".missing"); }
      catch (const std::runtime_error &) { failed = true; }
      catch (...) {}
    });
    Require(wait([] { return Permit::Inspect().waiting == 2; }) &&
                GetVisualFileBuffers().opened == opened, "neither queued decoder opened input");
    held.front().reset();
    Require(wait([&] { return gate.held.load(); }) && Permit::Inspect().active == Permit::Limit &&
                Permit::Inspect().waiting == 1, "earlier glTF owns the released permit through conversion");
    gate.resume.store(true);
    first.join();
    second.join();
    Require(loaded && failed && Permit::Inspect().active == Permit::Limit - 1 &&
                !Permit::Inspect().waiting, "both successful and throwing loaders return their permits");
    Require(bool(LoadItemRenderAsset(item)), "retry with the last available permit");
  }
  catch (...)
  {
    finish();
    throw;
  }
  finish();
  observed.reset();
  Require(!Permit::Inspect().active && !Permit::Inspect().waiting, "all visual permits returned");
  return {{"limit", Permit::Limit}, {"waiting", 2}, {"fifo", true}, {"retry", true}, {"retired", true}};
}

inline Json CheckVisualLoaderConstruction(const std::filesystem::path &report)
{
  auto folder = report;
  folder += ".visual-loader";
  Require(std::filesystem::create_directory(folder), "create isolated visual loader input");
  const auto model = folder / "model.gltf";
  const auto binary = folder / "model.bin";
  constexpr size_t fileBytes = 1024 * 1024;
  const auto writeBinary = [&](uint16_t thirdIndex)
  {
    std::ofstream out(binary, std::ios::binary | std::ios::trunc);
    const float vertices[] = {0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0};
    const uint16_t indices[] = {0, 1, thirdIndex};
    out.write(reinterpret_cast<const char *>(vertices), sizeof(vertices));
    out.write(reinterpret_cast<const char *>(indices), sizeof(indices));
    out.seekp(fileBytes - 1);
    out.put(0);
    Require(bool(out), "write valid interleaved glTF fixture and padding");
  };

  Json gltf = {
      {"asset", {{"version", "2.0"}}},
      {"buffers", Json::array({{{"uri", "model.bin"}, {"byteLength", fileBytes}}})},
      {"bufferViews", Json::array({
          {{"buffer", 0}, {"byteLength", 48}, {"byteStride", 16}},
          {{"buffer", 0}, {"byteOffset", 48}, {"byteLength", 6}}})},
      {"accessors", Json::array({
          {{"bufferView", 0}, {"componentType", 5126}, {"type", "VEC3"}, {"count", 3}},
          {{"bufferView", 1}, {"componentType", 5123}, {"type", "SCALAR"}, {"count", 3}}})},
      {"meshes", Json::array({{{"primitives", Json::array({
          {{"attributes", {{"POSITION", 0}}}, {"indices", 1}}})}}})}};
  const auto writeModel = [&]
  {
    std::ofstream out(model);
    out << gltf << "\nlegacy trailing note\n";
    Require(bool(out), "write complete legacy glTF document");
  };
  const auto modelName = model.string();
  writeBinary(2);
  writeModel();

  const auto before = GetVisualLoaderSources();
  size_t peak = 0, returned = 0;
  StlSourceStorage binaryRequest;
  binaryRequest.Buffer(fileBytes, sizeof(uint8_t));
  {
    observation::Scope observed;
    auto asset = CreatureGltfLoader::LoadFromFile(modelName);
    Require(asset && asset->primitives.size() == 1, "legacy JSON prefix and complete vertex views load");
    const auto &mesh = asset->primitives.front().mesh;
    Require(mesh.interleavedPosUv.size() == 15 && mesh.interleavedPosUv[5] == 1.f &&
                mesh.interleavedPosUv[11] == 1.f && mesh.interleavedPosUv[8] == 0.f && mesh.indices.size() == 3 &&
                mesh.indices[2] == 2, "strided position and packed index results match fixture");
    const auto observedLoad = observation::Snapshot();
    StlSourceStorage retained;
    AddVisualAssetControl<CreatureGltfMeshAsset>(retained);
    MeasureVisualPayload(*asset, retained);
    peak = observedLoad.peak;
    returned = observedLoad.live;
    Require(observedLoad.max_request == binaryRequest.bytes.requested &&
                observedLoad.peak < 2 * binaryRequest.bytes.requested &&
                observedLoad.live == retained.bytes.requested && observedLoad.peak > observedLoad.live,
            "one binary extent allocation and the independently measured final asset");
    asset.reset();
    Require(observation::Snapshot().live == 0, "cold glTF source and payload fully retire");
  }
  const auto index = [](VisualLoaderKind kind) { return static_cast<size_t>(kind); };
  const auto valid = GetVisualLoaderSources()[index(VisualLoaderKind::Gltf)];
  Require(valid.completed == before[index(VisualLoaderKind::Gltf)].completed + 1 &&
              valid.binaryBackingMax >= binaryRequest.bytes.requested &&
              valid.scratchBackingMax == 0,
          "production file and accessor observations cover the valid controlled fixture");
  gltf["accessors"][0]["count"] = 4;
  writeModel();
  Require(!CreatureGltfLoader::LoadFromFile(modelName),
          "position count must fit its view even when the binary has trailing data");
  gltf["accessors"][0]["count"] = 3.5;
  writeModel();
  Require(!CreatureGltfLoader::LoadFromFile(modelName),
          "fractional extents are rejected before conversion");
  gltf["accessors"][0]["count"] = 3;
  writeModel();
  writeBinary(3);
  Require(!CreatureGltfLoader::LoadFromFile(modelName),
          "triangle index must refer to a vertex in the decoded primitive");

  creature_item_icon_fixture::PlatformFixture platform;
  const auto root = IUPlatformPaths::Current().AssetRoot();
  const auto skeletonPath = (root / "models/creatures/human/geometry.geo.json").string();
  const auto itemPath = root / "models/items/bucket/model.gltf";
  auto &rigid = CreatureRigidModelCache::Instance();
  const auto rigidFolder = (root / "models/creatures/rigid_demo_walker").string();
  rigid.Clear();
  {
    observation::Scope observed;
    auto geometry = CreatureBoneSkeletonLoader::LoadFromFile(skeletonPath, {});
    Require(geometry && !geometry->bones.empty(), "cold skeletal source loads its geometry");
    geometry.reset();
    Require(observation::Snapshot().live == 0, "skeletal source releases file and geometry");
  }
  size_t itemPeak = 0, itemReturned = 0;
  {
    observation::Scope observed;
    auto asset = LoadItemRenderAsset(itemPath);
    Require(asset && !asset->Primitives.empty(), "cold item source loads the original item");
    StlSourceStorage retained;
    AddVisualAssetControl<ItemRenderAsset>(retained);
    MeasureVisualPayload(*asset, retained);
    const auto itemRequests = observation::Snapshot();
    itemPeak = itemRequests.peak;
    itemReturned = itemRequests.live;
    Require(itemReturned == retained.bytes.requested && itemPeak > itemReturned,
            "only the returned item allocation remains after cold decode");
    for (const auto &primitive : asset->Primitives)
      Require(primitive.Vertices.capacity() == primitive.Vertices.size() &&
                  primitive.Indices.capacity() == primitive.Indices.size(),
              "item vertex and index backing matches decoded counts without growth slack");
    asset.reset();
    Require(observation::Snapshot().live == 0, "cold item source and payload retire");
  }
  Require(bool(rigid.LoadParts(rigidFolder, "rigid_model.json")),
          "cold rigid source loads its original definition");
  rigid.Clear();
  const auto after = GetVisualLoaderSources();
  const auto &item = after[index(VisualLoaderKind::Item)];
  const auto &previousItem = before[index(VisualLoaderKind::Item)];
  Require(item.resourceRoots == previousItem.resourceRoots + 1 &&
              item.resourceFiles >= previousItem.resourceFiles + 2 &&
              item.resourcePathBackingMax > 0,
          "the real item resolves a single root for its binary and albedo paths");
  for (size_t i = 0; i < after.size(); ++i)
  {
    const auto &row = after[i];
    Require(row.completed == before[i].completed + 1 &&
                row.documents == before[i].documents +
                    (i == index(VisualLoaderKind::Gltf) ? 4 : 1) &&
                row.active == before[i].active && row.unclosedDocuments == 0 &&
                row.unsupportedSamples == 0 && row.jsonBytesMax && row.jsonHeapUpperMax &&
                row.pathUnitsMax && row.peakActive,
            "each production loader retires its stream and records the expected results");
  }
  writeBinary(2);
  {
    const auto original = gltf;
    const float values[] = {1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16};
    {
      std::fstream bin(binary, std::ios::in | std::ios::out | std::ios::binary);
      bin.seekp(64);
      bin.write(reinterpret_cast<const char *>(values), sizeof(values));
      Require(bool(bin), "write matrix and strided channel data");
    }
    auto &views = gltf["bufferViews"];
    views.push_back({{"buffer",0},{"byteOffset",64},{"byteLength",64},{"byteStride",16}});
    views.push_back({{"buffer",0},{"byteOffset",64},{"byteLength",64}});
    auto &accessors = gltf["accessors"];
    const auto add = [&](int view, const char *type, int count) {
      accessors.push_back({{"bufferView",view},{"componentType",5126},{"type",type},{"count",count}});
    };
    add(2,"VEC2",3);
    add(3,"MAT4",1);
    add(2,"SCALAR",2);
    add(2,"VEC3",2);
    add(2,"VEC4",2);
    gltf["meshes"][0]["primitives"][0]["attributes"]["TEXCOORD_0"] = 2;
    gltf["skins"] = Json::array({{{"joints",Json::array({0})},{"inverseBindMatrices",3}}});
    Json anim;
    for (const char *path : {"translation", "scale", "rotation"})
    {
      const int i = int(anim["channels"].size());
      anim["channels"].push_back({{"sampler",i},{"target",{{"node",0},{"path",path}}}});
      anim["samplers"].push_back({{"input",4},{"output",i == 2 ? 6 : 5}});
    }
    gltf["animations"] = Json::array({anim});
    writeModel();
    const auto loaded = CreatureGltfLoader::LoadFromFile(modelName);
    Require(loaded && loaded->animations.size() == 1 && loaded->animations[0].channels.size() == 3 &&
                loaded->skin.inverseBindMatrices.size() == 1, "borrowed glTF output owners");
    const auto &channels = loaded->animations[0].channels;
    const auto &mesh = loaded->primitives.at(0).mesh.interleavedPosUv;
    Require(mesh.at(8) == 5 && mesh.at(14) == 10 && loaded->skin.inverseBindMatrices[0][2][1] == 10 &&
                channels[0].keyTimes.at(1) == 5 && channels[0].keyVec3.at(1).z == 7 &&
                channels[1].keyVec3.at(1).y == 6 && channels[2].keyQuat.at(1).w == 8 &&
                channels[2].keyQuat.at(1).x == 5 &&
                GetVisualLoaderSources()[index(VisualLoaderKind::Gltf)].scratchBackingMax == 0,
            "strided UVs, column-major inverse bind and animation values survive binary release");
    gltf = original;
    writeModel();
    writeBinary(2);
  }
  const auto admission = CheckDecodeAdmission(modelName, fileBytes, itemPath);
  writeBinary(3);
  return {{"status", "PASS"}, {"borrowed_float_views", true}, {"gltf_binary_bytes", fileBytes}, {"admission", admission},
          {"gltf_publication", CheckGltfPublication(model, fileBytes, writeBinary, itemPath)},
          {"gltf_binary_requested", binaryRequest.bytes.requested},
          {"gltf_peak_requested", peak}, {"gltf_returned_requested", returned},
          {"item_overlap", CheckItemOverlap(itemPath, itemPeak, itemReturned)},
          {"item_peak_requested", itemPeak}, {"item_returned_requested", itemReturned},
          {"item_resource_roots", item.resourceRoots - previousItem.resourceRoots},
          {"item_resource_files", item.resourceFiles - previousItem.resourceFiles},
          {"legacy_json_prefix", true}, {"glTF_view_range_checked", true},
          {"extent_type_checked", true}, {"index_range_checked", true},
          {"constructors_checked", after.size()}};
}

} // namespace cutum::shared_visual_source_fixture
