// Stage 5 save integrity:
//   1. one atomic writer with an explicit durability policy;
//   2. column commit records: an incompletely written column is never read
//      as AIR, crashes roll back at world open, damaged columns quarantine;
//   3. chunks.json format_version refusal and the per-world block id table;
//   4. job worker exceptions are reported before the process terminates.
// `--bench <world folder>` measures the save cost of the durability policy on
// a copy of a real world (the folder itself is never written).

#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Jobs/JobThreadPool.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/BlockIdTable.h"
#include "World/IO/ChunkStorageService.h"
#include "World/IO/JsonChunkSerializer.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/Math/BlockTypes.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace cutum
{
void CubatariumLogInfo(const char *, const std::string &) {}
void CubatariumLogError(const char *, const std::string &) {}
} // namespace cutum

namespace
{
namespace fs = std::filesystem;
using namespace cutum;

int Failures = 0;

void Expect(bool condition, const std::string &message)
{
  if (!condition)
  {
    std::cerr << "save_integrity_test: FAIL: " << message << std::endl;
    ++Failures;
  }
}

fs::path FreshFolder(const char *name)
{
  const auto folder = fs::temp_directory_path() /
                      (std::string("cubatarium_save_integrity_") + name + "_" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::remove_all(folder);
  fs::create_directories(folder);
  return folder;
}

std::string ReadText(const fs::path &path)
{
  std::ifstream input(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> ReadBytes(const fs::path &path)
{
  std::ifstream input(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

size_t CountFiles(const fs::path &folder)
{
  size_t count = 0;
  if (fs::exists(folder))
    for (const auto &entry : fs::recursive_directory_iterator(folder))
      count += entry.is_regular_file();
  return count;
}

// ---------------------------------------------------------------- step 1 --

void TestAtomicWriter()
{
  const auto folder = FreshFolder("atomic");
  const auto target = folder / "nested" / "file.json";
  for (const auto durability : {WorldFileDurability::CacheOnly, WorldFileDurability::Ordered,
                                WorldFileDurability::Flushed})
  {
    const std::string payload = "payload-" + std::to_string(static_cast<int>(durability));
    const auto error = WriteWorldFileBytesAtomically(target, payload.data(), payload.size(), durability);
    Expect(!error, "atomic write succeeds for every durability");
    Expect(ReadText(target) == payload, "atomic write replaces the whole file");
    Expect(!fs::exists(fs::path(target.string() + ".tmp")), "no temporary file is left behind");
  }

  // A directory occupying the target cannot be replaced: the old state and
  // no temporary remain, and the failed step is reported.
  const auto blocked = folder / "blocked.json";
  fs::create_directories(blocked / "child");
  WorldFileWriteStage stage = WorldFileWriteStage::None;
  const std::string payload = "x";
  const auto error = WriteWorldFileBytesAtomically(blocked, payload.data(), payload.size(),
                                                   WorldFileDurability::Flushed, &stage);
  Expect(error && stage == WorldFileWriteStage::Replace, "replace failure is reported as such");
  Expect(fs::is_directory(blocked) && !fs::exists(fs::path(blocked.string() + ".tmp")),
         "failed replace keeps the target and removes the temporary");

  // A directory occupying the temporary name fails at open.
  const auto open_blocked = folder / "open.json";
  fs::create_directories(fs::path(open_blocked.string() + ".tmp") / "child");
  stage = WorldFileWriteStage::None;
  Expect(WriteWorldFileBytesAtomically(open_blocked, payload.data(), payload.size(),
                                       WorldFileDurability::Ordered, &stage) &&
             stage == WorldFileWriteStage::Open && !fs::exists(open_blocked),
         "open failure is reported and publishes nothing");

  // Exceptions from the writer leave no temporary and propagate.
  bool thrown = false;
  try
  {
    (void)WriteWorldFileAtomically(folder / "throws.json", [](std::ostream &) {
      throw std::runtime_error("encoder failed");
    });
  }
  catch (const std::runtime_error &)
  {
    thrown = true;
  }
  Expect(thrown && !fs::exists(folder / "throws.json.tmp") && !fs::exists(folder / "throws.json"),
         "writer exceptions propagate without publishing");

  Expect(TerrainFileDurability() == WorldFileDurability::Ordered,
         "terrain writes are not flushed outside explicit saves");
  {
    const ScopedDurableTerrainWrites durable;
    Expect(TerrainFileDurability() == WorldFileDurability::Flushed,
           "explicit/exit saves flush terrain writes");
    {
      const ScopedDurableTerrainWrites nested;
      Expect(TerrainFileDurability() == WorldFileDurability::Flushed, "durable scopes nest");
    }
    Expect(TerrainFileDurability() == WorldFileDurability::Flushed, "outer scope still durable");
  }
  Expect(TerrainFileDurability() == WorldFileDurability::Ordered, "durable scope ends");
  fs::remove_all(folder);
}

// ---------------------------------------------------------------- step 2 --

struct Fixture
{
  std::shared_ptr<UBlockDefinitionStorage> definitions = std::make_shared<UBlockDefinitionStorage>();
  std::unique_ptr<UBlockRegistry> registry;

  Fixture()
  {
    BlockDefinition stone, dirt;
    stone.Name = "stone";
    stone.Physics = BlockPhysicsProfile::Solid();
    dirt.Name = "dirt";
    dirt.Physics = BlockPhysicsProfile::Solid();
    definitions->ReplaceAll({{8, stone}, {12, dirt}}, {{"stone", 8}, {"dirt", 12}});
    registry = std::make_unique<UBlockRegistry>(nullptr, definitions);
  }
};

// A column with stone at the bottom of slices -4..0 and air above.
void BuildColumn(UBlockWorld &world, glm::ivec3 column)
{
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (int cy = -4; cy <= 0; ++cy)
    world.SetBlock(glm::ivec3(column.x, cy, column.z) * CHUNK_SIZE + glm::ivec3(1, 1, 1), 8);
}

void TestColumnCommitRecord(const Fixture &fixture)
{
  const auto folder = FreshFolder("commit");
  const auto world_folder = folder.string();
  const glm::ivec3 column(3, 0, -2);
  const glm::ivec3 grown(5, 0, -2);
  UChunkStorageService storage;
  UBlockWorld world;
  BuildColumn(world, column);
  BuildColumn(world, grown);

  const fs::path light = storage.ColumnLightFilePath(world_folder, column);
  const fs::path temp = light.string() + ".tmp";
  Expect(fs::create_directories(temp), "own first-light blocker");
  unsigned calls = 0;
  std::error_code failure;
  const auto save = [&](const std::function<void()> &prepare) {
    return storage.SaveTerrainColumn(column, world, world_folder, *fixture.registry,
                                     319, -64, &failure, false, prepare);
  };
  Expect(!save([&] { ++calls; }) && failure && !calls && !CountFiles(folder) &&
             !storage.HasPendingColumnCommit(world_folder, column),
         "blocked first light leaves ID table and commit record untouched");
  Expect(fs::remove(temp), "release owned blocker");
  bool refused = false;
  try
  {
    save([&] {
      ++calls;
      Expect(fs::is_regular_file(temp) && !fs::exists(light),
             "first file staged but not published before ID resolution");
      throw BlockIdTableError("injected incompatible block IDs");
    });
  }
  catch (const BlockIdTableError &) { refused = true; }
  Expect(refused && calls == 1 && !CountFiles(folder),
         "failed ID resolution releases the temporary file without publishing a column");
  Expect(save([&] { ++calls; }) && calls == 2,
         "a first column save succeeds with exactly one preparation");
  Expect(!storage.HasPendingColumnCommit(world_folder, column),
         "a completed column write leaves no commit record");
  Expect(storage.GetHighestChunkSliceOnDisk(world_folder, column) == 0,
         "a complete first save writes every slice up to the data top");

  // A crash in the middle of a first save of another column: the commit
  // record is on disk, slice -2 is missing below the highest written slice.
  const glm::ivec3 crashed(4, 0, -2);
  Expect(storage.BeginColumnCommit(world_folder, crashed, kNoChunkSliceOnDisk),
         "commit record is written");
  for (const int cy : {-4, -3, -1, 0})
  {
    UChunk slice(glm::ivec3(crashed.x, cy, crashed.z));
    slice.SetBlockLocal({1, 1, 1}, 8);
    Expect(storage.SaveChunk(glm::ivec3(crashed.x, cy, crashed.z), slice, world_folder,
                             *fixture.registry),
           "partial slice write");
  }
  const glm::ivec3 hole(crashed.x, -2, crashed.z);
  Expect(!storage.ReadKnownAbsentTerrainSlice(world_folder, hole),
         "a missing slice of an uncommitted column is never known AIR");
  // Without the record (a save written before records existed) the legacy
  // reading of a missing internal slice is unchanged.
  fs::rename(UChunkStorageService::PendingColumnRecordPath(world_folder, crashed),
             folder / "parked_record.json");
  Expect(bool(storage.ReadKnownAbsentTerrainSlice(world_folder, hole)),
         "legacy columns without a record keep their historical AIR reading");
  fs::rename(folder / "parked_record.json",
             UChunkStorageService::PendingColumnRecordPath(world_folder, crashed));

  // A crash while a committed column grows: slices above the committed top
  // are uncommitted; the committed slices are kept.
  Expect(storage.SaveTerrainColumn(grown, world, world_folder, *fixture.registry, 319, -64),
         "grown column: first committed save");
  {
    // Simulate a crash after the record and one new slice (2 is missing).
    Expect(storage.BeginColumnCommit(world_folder, grown, 0), "growth record");
    Expect(storage.BeginColumnCommit(world_folder, grown, 2),
           "an existing record keeps the older committed top");
    UChunk top(glm::ivec3(grown.x, 3, grown.z));
    top.SetBlockLocal({0, 0, 0}, 8);
    Expect(storage.SaveChunk(glm::ivec3(grown.x, 3, grown.z), top, world_folder, *fixture.registry),
           "uncommitted upper slice");
  }

  // World open: recovery rolls both columns back to their committed state.
  const auto recovery = storage.RecoverUncommittedColumns(world_folder);
  Expect(recovery.columns == 2 && recovery.first_error.empty(), "both records are recovered");
  Expect(recovery.slices == 5, "4 partial slices of the new column + 1 uncommitted upper slice");
  Expect(!recovery.quarantine_folder.empty() &&
             CountFiles(recovery.quarantine_folder) == recovery.slices + 2 /* records */,
         "rolled-back files are kept in quarantine, not deleted");
  Expect(storage.GetHighestChunkSliceOnDisk(world_folder, crashed) == kNoChunkSliceOnDisk,
         "an uncommitted first save reads as never saved (worldgen regenerates it)");
  Expect(storage.GetHighestChunkSliceOnDisk(world_folder, grown) == 0,
         "a grown column returns to its committed top");
  Expect(storage.GetHighestChunkSliceOnDisk(world_folder, column) == 0,
         "committed columns are untouched by recovery");
  Expect(!storage.HasPendingColumnCommit(world_folder, crashed) &&
             !storage.HasPendingColumnCommit(world_folder, grown),
         "recovery retires the records");
  Expect(storage.RecoverUncommittedColumns(world_folder).columns == 0, "recovery is idempotent");

  // Quarantine of an unreadable column moves every file and forgets it.
  const auto quarantine = (folder / "quarantine" / "manual").string();
  size_t moved = 0;
  std::string error;
  Expect(storage.MoveTerrainColumnToQuarantine(world_folder, column, quarantine, &moved, &error) &&
             error.empty(),
         "quarantine moves the column");
  Expect(moved == 5, "quarantine moved every slice of the column (-4..0)");
  Expect(storage.GetHighestChunkSliceOnDisk(world_folder, column) == kNoChunkSliceOnDisk &&
             !fs::exists(UChunkStorageService::ColumnLightFilePath(world_folder, column)),
         "a quarantined column has no files left in the world");
  fs::remove_all(folder);
}

void TestRecoveryPreservesDamagedEvidence(const Fixture &fixture)
{
  const auto folder = FreshFolder("damaged_record");
  const auto world_folder = folder.string();
  const glm::ivec3 column(1, 0, 3);
  UChunkStorageService storage;
  UBlockWorld world;
  BuildColumn(world, column);
  Expect(storage.SaveTerrainColumn(column, world, world_folder, *fixture.registry, 319, -64),
         "fixture for interrupted quarantine");
  const fs::path marker = storage.PendingColumnRecordPath(world_folder, column);
  Expect(storage.BeginColumnCommit(world_folder, column, kNoChunkSliceOnDisk),
         "create damaged record fixture");
  for (const char *bad : {
           "{", R"({"format_version":2,"column":[1,3],"committed_top":null})",
           R"({"format_version":1,"column":[1,4],"committed_top":null})",
           R"({"format_version":1,"column":[1.0,3],"committed_top":null})",
           R"({"format_version":1,"column":[1,3],"committed_top":0,"committed_top":null})",
           R"({"format_version":1,"column":[1,3],"committed_top":"0"})",
           R"({"format_version":1,"column":[1,3],"committed_top":4294967296})",
           R"({"format_version":1,"column":[1,3],"committed_top":4})"})
  {
    std::ofstream(marker, std::ios::binary | std::ios::trunc) << bad;
    const auto recovery = storage.RecoverUncommittedColumns(world_folder);
    Expect(!recovery.first_error.empty() && recovery.columns == 0 &&
               ReadText(marker) == bad && CountFiles(folder / "chunks") == 5,
           "invalid commit metadata leaves both evidence and terrain intact");
  }
  Expect(storage.CompleteColumnCommit(world_folder, column), "repair test marker");
  Expect(storage.BeginColumnCommit(world_folder, column, 0), "old growth marker");
  const auto target = folder / "quarantine" / "manual";
  const auto collision = target / "chunks" / "1_0_3.cchunk";
  fs::create_directories(collision.parent_path());
  std::ofstream(collision, std::ios::binary) << "previous";
  size_t moved = 0;
  std::string error;
  Expect(!storage.MoveTerrainColumnToQuarantine(world_folder, column, target.string(),
                                                &moved, &error) &&
             !error.empty() && moved == 4 && ReadText(collision) == "previous" &&
             storage.HasPendingColumnCommit(world_folder, column) &&
             !storage.ReadKnownAbsentTerrainSlice(world_folder, {1, -4, 3}),
         "an interrupted move keeps the marker and never replaces an existing backup");
  const auto recovery = storage.RecoverUncommittedColumns(world_folder);
  Expect(recovery.first_error.empty() && recovery.columns == 1 && recovery.slices == 1 &&
             !storage.HasPendingColumnCommit(world_folder, column) &&
             CountFiles(folder / "chunks") == 0 && ReadText(collision) == "previous",
         "reopening the world completes an interrupted quarantine without losing slices");
  fs::remove_all(folder);
}

// ---------------------------------------------------------------- step 3 --

void TestStorageFormatVersion()
{
  const auto folder = FreshFolder("format");
  const auto world_folder = folder.string();
  Expect(!UChunkStorageService::ReadStorageFormatVersion(world_folder) &&
             UChunkStorageService::DescribeUnsupportedStorageFormat(world_folder).empty(),
         "a folder without a marker is opened as this build's format");
  UChunkStorageService storage;
  Expect(storage.WriteStorageMarker(world_folder), "marker written");
  Expect(UChunkStorageService::ReadStorageFormatVersion(world_folder) ==
             UChunkStorageService::kStorageFormatVersion,
         "the marker records the current format");
  Expect(ReadText(folder / "chunks.json") ==
             R"({"format_version":4,"legacy_json":true,"storage":"binary"})",
         "the marker bytes are unchanged from previous builds");
  Expect(UChunkStorageService::DescribeUnsupportedStorageFormat(world_folder).empty(),
         "the current format opens");
  {
    std::ofstream marker(folder / "chunks.json", std::ios::binary | std::ios::trunc);
    marker << R"({"format_version":5,"legacy_json":true,"storage":"binary"})";
  }
  const auto refusal = UChunkStorageService::DescribeUnsupportedStorageFormat(world_folder);
  Expect(refusal.find("newer version") != std::string::npos &&
             refusal.find("format 5") != std::string::npos,
         "a newer format is refused with a clear message");
  for (const auto *invalid : {"{", R"({"format_version":"5"})", R"({"format_version":0})",
                              R"({"format_version":4294967300})",
                              R"({"format_version":5,"format_version":4})"})
  {
    std::ofstream(folder / "chunks.json", std::ios::binary | std::ios::trunc) << invalid;
    Expect(!UChunkStorageService::DescribeUnsupportedStorageFormat(world_folder).empty() &&
               ReadText(folder / "chunks.json") == invalid,
           "corruption and oversized versions cannot bypass the format guard");
  }
  std::ofstream(folder / "chunks.json", std::ios::binary | std::ios::trunc)
      << R"({"storage":"per_file"})";
  Expect(UChunkStorageService::DescribeUnsupportedStorageFormat(world_folder).empty(),
         "a valid unversioned legacy marker is still supported");
  fs::remove_all(folder);
}

void TestBlockIdTable(const Fixture &fixture)
{
  const std::vector<std::pair<BlockId, std::string>> runtime = {
      {5, "dirt"}, {6, "stone"}, {7, "sand"}};
  // Identity: the table matches the catalog.
  {
    BlockIdTable stored;
    stored.names = {{5, "dirt"}, {6, "stone"}, {7, "sand"}};
    const auto resolved = ResolveBlockIdTable(stored, runtime, {});
    Expect(!resolved.remap && !resolved.table_changed && resolved.table == stored,
           "a matching table installs no remap and is not rewritten");
  }
  // Legacy world: no table yet.
  {
    const auto resolved = ResolveBlockIdTable(std::nullopt, runtime, {});
    Expect(!resolved.remap && resolved.table_changed && resolved.table.names.size() == 3 &&
               resolved.table.names.at(6) == "stone",
           "a legacy world pins its ids as the current runtime ids");
    const auto round_trip = BlockIdTable::FromJson(resolved.table.ToJson());
    Expect(round_trip && *round_trip == resolved.table, "the table round-trips through JSON");
  }
  // Mismatch: two blocks swapped ids, one block disappeared, one is new.
  {
    BlockIdTable stored;
    stored.names = {{5, "stone"}, {6, "dirt"}, {9, "removed_block"}};
    int placeholders = 0;
    const auto resolved = ResolveBlockIdTable(stored, runtime, [&](const std::string &name) {
      ++placeholders;
      return name == "removed_block" ? BlockId(4100) : BlockId(BLOCK_AIR);
    });
    Expect(resolved.remap && placeholders == 1, "a mismatch installs a remap");
    Expect(resolved.remap->ToRuntime(5) == 6 && resolved.remap->ToRuntime(6) == 5 &&
               resolved.remap->ToDisk(6) == 5 && resolved.remap->ToDisk(5) == 6,
         "swapped ids map by name in both directions");
    Expect(resolved.remap->ToRuntime(9) == 4100 && resolved.remap->ToDisk(4100) == 9,
           "a removed block keeps its name through a placeholder");
    Expect(resolved.table.names.at(7) == "sand" && resolved.remap->ToDisk(7) == 7,
           "a new block is appended at its runtime id when free");
    Expect(resolved.remap->ToRuntime(BLOCK_AIR) == BLOCK_AIR, "AIR never remaps");
  }
  // A new block whose runtime id is taken in the world table gets a free id.
  {
    BlockIdTable stored;
    stored.names = {{5, "dirt"}, {6, "stone"}, {7, "glass"}};
    const auto resolved = ResolveBlockIdTable(stored, runtime, [](const std::string &) {
      return BlockId(4200);
    });
    Expect(resolved.remap && resolved.table.names.at(1) == "sand" &&
               resolved.remap->ToDisk(7) == 1 && resolved.remap->ToRuntime(1) == 7,
           "a colliding new block takes the lowest free disk id");
  }
  Expect(!BlockIdTable::FromJson(R"({"format_version":2,"blocks":{}})") &&
             !BlockIdTable::FromJson(R"({"format_version":1,"blocks":{"0":"air"}})") &&
             !BlockIdTable::FromJson("not json"),
         "unknown, newer or malformed tables are never guessed");

  Expect(!BlockIdTable::FromJson(R"({"format_version":1,"blocks":{"5":"a","05":"b"}})") &&
             !BlockIdTable::FromJson(R"({"format_version":1,"blocks":{"1":"a","2":"a"}})") &&
             !BlockIdTable::FromJson(R"({"format_version":1,"blocks":{"5":"a","5":"b"}})") &&
             !BlockIdTable::FromJson(R"({"format_version":1,"blocks":{},"blocks":{}})") &&
             !BlockIdTable::FromJson(R"({"format_version":4294967297,"blocks":{}})"),
         "duplicate or invalid block IDs, names and oversized versions are rejected");
  for (BlockId unsupported : {BlockId(0), BlockId(6)})
  {
    BlockIdTable stored;
    stored.names = {{8, "removed_block"}};
    bool refused = false;
    try
    {
      (void)ResolveBlockIdTable(stored, runtime, [&](const std::string &) { return unsupported; });
    }
    catch (const std::runtime_error &)
    {
      refused = true;
    }
    Expect(refused, "an unavailable or aliased placeholder cannot silently change saved blocks");
  }

  // Serializers: no remap keeps bytes identical; a remap rewrites only ids.
  const glm::ivec3 coord(1, -2, 3);
  UChunk chunk(coord);
  chunk.SetBlockLocal({0, 0, 0}, 8);
  chunk.SetBlockLocal({1, 0, 0}, 12);
  chunk.SetBlockLocal({2, 3, 4}, 8);
  BlockIdRemap remap;
  for (size_t i = 0; i < remap.to_runtime.size(); ++i)
    remap.to_runtime[i] = remap.to_disk[i] = static_cast<BlockId>(i);
  remap.to_disk[8] = 30;
  remap.to_runtime[30] = 8;
  remap.to_disk[12] = 31;
  remap.to_runtime[31] = 12;
  for (int format = 0; format < 2; ++format)
  {
    std::unique_ptr<IUChunkSerializer> plain, mapped;
    if (format == 0)
    {
      plain = std::make_unique<UBinaryChunkSerializer>();
      mapped = std::make_unique<UBinaryChunkSerializer>();
    }
    else
    {
      plain = std::make_unique<UJsonChunkSerializer>();
      mapped = std::make_unique<UJsonChunkSerializer>();
    }
    mapped->SetBlockIdRemap(&remap);
    const auto plain_bytes = plain->Serialize(coord, chunk).bytes;
    const auto mapped_bytes = mapped->Serialize(coord, chunk).bytes;
    Expect(plain_bytes != mapped_bytes, "a remap changes the stored ids");
    const auto decoded = mapped->Deserialize(mapped_bytes, coord, *fixture.registry);
    UBlockWorld world;
    decoded.ApplyTo(world);
    Expect(world.GetBlock(coord * CHUNK_SIZE) == 8 &&
               world.GetBlock(coord * CHUNK_SIZE + glm::ivec3(1, 0, 0)) == 12 &&
               world.GetBlock(coord * CHUNK_SIZE + glm::ivec3(2, 3, 4)) == 8,
           "remapped frames read back as runtime ids");
    const auto conflict = mapped->Deserialize(plain_bytes, coord, *fixture.registry);
    Expect(!conflict.HasDecodedTerrainFrame(coord),
           "an unnamed disk ID cannot alias a remapped runtime block");
    UChunk unbound(coord);
    unbound.SetBlockLocal({1, 0, 0}, 30);
    bool refused = false;
    try
    {
      (void)mapped->Serialize(coord, unbound);
    }
    catch (const std::runtime_error &)
    {
      refused = true;
    }
    Expect(refused, "an unnamed runtime ID cannot overwrite a remapped disk block");
    const auto misread = plain->Deserialize(mapped_bytes, coord, *fixture.registry);
    UBlockWorld raw;
    misread.ApplyTo(raw);
    Expect(raw.GetBlock(coord * CHUNK_SIZE) == 30, "the stored ids really are disk ids");
  }
  // The storage service honours settings: null remap = historical bytes.
  {
    UChunkStorageService plain_storage;
    ChunkStorageSettings settings;
    settings.blockIdRemap = std::make_shared<const BlockIdRemap>(remap);
    UChunkStorageService mapped_storage(settings);
    UBinaryChunkSerializer reference;
    Expect(plain_storage.SerializeChunk(coord, chunk).bytes == reference.Serialize(coord, chunk).bytes,
           "worlds with matching packs keep byte-identical chunk files");
    Expect(mapped_storage.SerializeChunk(coord, chunk).bytes != reference.Serialize(coord, chunk).bytes,
           "settings carry the remap into storage writes");
  }
}

// ---------------------------------------------------------------- step 4 --

void TestWorkerExceptionReport(const char *self)
{
  const auto folder = FreshFolder("worker");
  const auto log = folder / "stderr.txt";
  const std::string command = "\"\"" + std::string(self) + "\" --throw-in-worker 2> \"" +
                              log.string() + "\"\"";
  const int status = std::system(command.c_str());
  const auto text = ReadText(log);
  Expect(status != 0, "an escaping worker exception still terminates the process");
  Expect(text.find("SaveIntegrityWorker") != std::string::npos &&
             text.find("tag 42") != std::string::npos &&
             text.find("injected worker failure") != std::string::npos,
         "the job kind, tag and message are reported first: " + text);
  fs::remove_all(folder);
}

int ThrowInWorker()
{
#ifdef _WIN32
  // The default abort dialog would block an unattended test run.
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
  UJobThreadPool pool(1, "SaveIntegrityWorker");
  pool.TryEnqueue([] { throw std::runtime_error("injected worker failure"); }, 42);
  pool.WaitIdle();
  return 0;
}

// ------------------------------------------------------------ roundtrip --

// Every chunk file of a real world decodes and re-encodes to the same bytes
// through the storage service when no block id remap is active (worlds whose
// table matches the catalog). Reads only.
int RoundTrip(const fs::path &world, const Fixture &fixture)
{
  if (!fs::exists(world / "chunks"))
  {
    std::cerr << "roundtrip: not a world folder: " << world << std::endl;
    return 2;
  }
  UChunkStorageService storage;
  size_t files = 0, identical = 0;
  for (const auto &entry : fs::directory_iterator(world / "chunks"))
  {
    if (entry.path().extension() != ".cchunk")
      continue;
    const auto stem = entry.path().stem().string();
    glm::ivec3 coord;
    if (std::sscanf(stem.c_str(), "%d_%d_%d", &coord.x, &coord.y, &coord.z) != 3)
      continue;
    ++files;
    const auto bytes = ReadBytes(entry.path());
    const auto buffer = storage.DeserializeChunk(bytes, coord, ChunkDiskFormat::Binary, *fixture.registry);
    UBlockWorld scratch;
    if (!ApplyTerrainSliceLoad(scratch, coord, &buffer, nullptr, {{coord.x, 0, coord.z}, 1}, 1, false))
    {
      std::cerr << "roundtrip: cannot decode " << entry.path() << std::endl;
      continue;
    }
    const auto snapshot = scratch.GetChunkManager().MakeTerrainSaveSnapshot(coord);
    const auto encoded = snapshot ? storage.SerializeChunk(coord, *snapshot).bytes
                                  : storage.SerializeChunk(coord, UChunk(coord)).bytes;
    if (encoded == bytes)
      ++identical;
    else
      std::cerr << "roundtrip: bytes differ " << entry.path() << std::endl;
  }
  std::printf("roundtrip: %zu/%zu chunk files byte-identical\n", identical, files);
  return files && identical == files ? 0 : 1;
}

// ---------------------------------------------------------------- bench --

int Bench(const fs::path &source)
{
  if (!fs::exists(source / "chunks"))
  {
    std::cerr << "bench: not a world folder: " << source << std::endl;
    return 2;
  }
  // Re-save every slice and the 7 metadata files of a copy, the way the
  // cooperative save writes them, once per durability.
  std::vector<std::pair<fs::path, std::vector<uint8_t>>> slices, metadata;
  for (const auto &entry : fs::directory_iterator(source / "chunks"))
    if (entry.path().extension() == ".cchunk")
      slices.emplace_back(entry.path().filename(), ReadBytes(entry.path()));
  for (const char *name : {"chunks.json", "users.json", "creatures.json", "ownership_snapshot.json",
                           "ownership_snapshot.previous.json", "world_data.json", "column_light.json"})
    if (fs::exists(source / name))
      metadata.emplace_back(name, ReadBytes(source / name));
  const auto copy = FreshFolder("bench");
  fs::create_directories(copy / "chunks");
  const auto run = [&](WorldFileDurability terrain, WorldFileDurability meta) {
    const auto started = std::chrono::steady_clock::now();
    double worst_meta = 0.0;
    for (const auto &[name, bytes] : slices)
      if (WriteWorldFileBytesAtomically(copy / "chunks" / name, bytes.data(), bytes.size(), terrain))
        throw std::runtime_error("bench slice write failed");
    const auto terrain_done = std::chrono::steady_clock::now();
    for (const auto &[name, bytes] : metadata)
    {
      const auto file_started = std::chrono::steady_clock::now();
      if (WriteWorldFileBytesAtomically(copy / name, bytes.data(), bytes.size(), meta))
        throw std::runtime_error("bench metadata write failed");
      worst_meta = std::max(worst_meta, std::chrono::duration<double, std::milli>(
                                            std::chrono::steady_clock::now() - file_started).count());
    }
    const auto done = std::chrono::steady_clock::now();
    return std::array<double, 3>{
        std::chrono::duration<double, std::milli>(terrain_done - started).count(),
        std::chrono::duration<double, std::milli>(done - terrain_done).count(), worst_meta};
  };
  const auto report = [&](const char *label, WorldFileDurability terrain, WorldFileDurability meta) {
    run(terrain, meta); // warm the cache and the target files
    std::array<double, 3> best{1e30, 1e30, 1e30};
    for (int i = 0; i < 5; ++i)
    {
      const auto sample = run(terrain, meta);
      for (int k = 0; k < 3; ++k)
        best[k] = std::min(best[k], sample[k]);
    }
    std::printf("%-34s slices=%zu terrain_ms=%.1f metadata_files=%zu metadata_ms=%.1f "
                "worst_metadata_file_ms=%.2f\n",
                label, slices.size(), best[0], metadata.size(), best[1], best[2]);
  };
  report("before (all Ordered)", WorldFileDurability::Ordered, WorldFileDurability::Ordered);
  report("autosave after (meta Flushed)", WorldFileDurability::Ordered, WorldFileDurability::Flushed);
  report("explicit/exit save (all Flushed)", WorldFileDurability::Flushed, WorldFileDurability::Flushed);
  fs::remove_all(copy);
  return 0;
}
} // namespace

int main(int argc, char **argv)
{
  if (argc > 1 && std::strcmp(argv[1], "--throw-in-worker") == 0)
    return ThrowInWorker();
  if (argc > 2 && std::strcmp(argv[1], "--bench") == 0)
    return Bench(argv[2]);
  const Fixture fixture;
  if (argc > 2 && std::strcmp(argv[1], "--roundtrip") == 0)
    return RoundTrip(argv[2], fixture);
  TestAtomicWriter();
  TestColumnCommitRecord(fixture);
  TestRecoveryPreservesDamagedEvidence(fixture);
  TestStorageFormatVersion();
  TestBlockIdTable(fixture);
  TestWorkerExceptionReport(argv[0]);
  if (Failures)
  {
    std::cerr << "save_integrity_test: " << Failures << " failure(s)" << std::endl;
    return 1;
  }
  std::cout << "save_integrity_test: PASS" << std::endl;
  return 0;
}
