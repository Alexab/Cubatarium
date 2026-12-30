#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Progress/IUProgressSink.h"
#include "Core/QA/IUNativeQaHook.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/Cooperative/IUCooperativeWorldOp.h"
#include "World/Core/World.h"
#include "World/Core/WorldCooperativeOps.h"
#include "World/Persistence/WorldQuarantineService.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

namespace cutum_test
{

namespace
{

namespace fs = std::filesystem;

int Failures = 0;

void Check(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [cooperative_world_ops]: " << msg << "\n";
    ++Failures;
  }
}

struct TempWorldDir
{
  fs::path Path;
  explicit TempWorldDir(const char *tag)
  {
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    Path = fs::temp_directory_path() /
           ("cubatarium_coop_" + std::string(tag) + "_" + std::to_string(stamp));
    fs::create_directories(Path);
  }
  ~TempWorldDir()
  {
    std::error_code ec;
    fs::remove_all(Path, ec);
  }
};

struct RecordingQaHook final : public cutum::IUNativeQaHook
{
  bool Wants{true};
  mutable int Writes{0};
  mutable std::string LastPretty;
  bool WantsIncompleteTerrainSaveDump() const override { return Wants; }
  void WriteIncompleteTerrainSaveDump(
      const std::string &pretty_json,
      const std::string & /*compact_json*/) const override
  {
    ++Writes;
    LastPretty = pretty_json;
  }
};

std::shared_ptr<cutum::UWorld> CreateCoopTestWorld()
{
  auto tex_base = std::make_shared<cutum::UTextureBaseStorage>();
  auto tex_cube = std::make_shared<cutum::UTextureCubeStorage>(tex_base);
  auto defs = std::make_shared<cutum::UBlockDefinitionStorage>();
  {
    cutum::BlockDefinition stone{};
    stone.Id = 1;
    stone.Name = "stone";
    stone.Physics = cutum::BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{1, stone}}, {{"stone", 1}});
  }
  auto world = std::make_shared<cutum::UWorld>(tex_cube, nullptr);
  world->SetBlockDefinitionStorage(defs);
  world->GetBlockRegistry().Reload();
  cutum::ProceduralSettings settings = world->GetProceduralSettings();
  settings.MinHeight = 0;
  settings.MaxHeight = 31;
  settings.SeaLevel = 8;
  settings.AsyncChunkGeneration = false;
  settings.AsyncChunkIo = false;
  world->SetProceduralSettings(settings, /*regenerate_now=*/false);
  return world;
}

void TestStrategyRegistryAndQaHook()
{
  Check(cutum::GetCooperativeWorldOp(cutum::WorldCoopKind::Load).Kind() ==
            cutum::WorldCoopKind::Load,
        "Load strategy reports WorldCoopKind::Load");
  Check(cutum::GetCooperativeWorldOp(cutum::WorldCoopKind::Save).Kind() ==
            cutum::WorldCoopKind::Save,
        "Save strategy reports WorldCoopKind::Save");
  Check(cutum::GetCooperativeWorldOp(cutum::WorldCoopKind::Create).Kind() ==
            cutum::WorldCoopKind::Create,
        "Create strategy reports WorldCoopKind::Create");

  const cutum::IUNativeQaHook *prev = cutum::UNativeQaHookRegistry::GetHook();
  RecordingQaHook hook;
  cutum::UNativeQaHookRegistry::SetHook(&hook);
  const cutum::IUNativeQaHook *active = cutum::UNativeQaHookRegistry::GetHook();
  Check(active == &hook && active->WantsIncompleteTerrainSaveDump(),
        "UNativeQaHookRegistry registers custom IUNativeQaHook");
  active->WriteIncompleteTerrainSaveDump("[]", "[]");
  Check(hook.Writes == 1 && hook.LastPretty == "[]",
        "Registered QA hook receives incomplete terrain save dump");
  cutum::UNativeQaHookRegistry::SetHook(prev);
}

void TestQuarantineServiceRules()
{
  auto world = CreateCoopTestWorld();
  const glm::ivec3 col(2, 0, -3);
  const std::string err =
      cutum::UWorldQuarantineService::FormatUnreadableColumnSaveError(col);
  Check(err.find("32") != std::string::npos &&
            err.find("-48") != std::string::npos,
        "Quarantine error formats block-space coordinates");

  std::unordered_set<glm::ivec3, cutum::IVec3Hash> modified{
      glm::ivec3(2, 0, -3)};
  Check(cutum::UWorldQuarantineService::HasPendingNonQuarantinedEdits(*world,
                                                                      modified),
        "Non-quarantined modified chunk counts as pending edit");
  cutum::UWorldQuarantineService::ClearForWorldReset(*world);
  Check(!cutum::UWorldQuarantineService::IsColumnQuarantined(*world, col),
        "ClearForWorldReset leaves column non-quarantined");
}

void TestSaveAndLoadAndCancelLifecycle()
{
  TempWorldDir dir("roundtrip");
  auto world = CreateCoopTestWorld();
  world->SetWorldFolderPath(dir.Path.string());

  // 1) Save an empty headless world cooperatively to disk
  cutum::UWorldCooperativeSession session;
  cutum::ULatestProgressSink sink;
  session.BeginSave(*world, dir.Path.string(),
                    /*resume_streaming_after_save=*/false);
  Check(session.Active && session.Kind == cutum::WorldCoopKind::Save,
        "BeginSave activates Save cooperative session");
  Check(session.BlocksStreamingTick(),
        "Active Save session blocks streaming tick");

  int ticks = 0;
  bool done = false;
  while (!done && ticks < 200)
  {
    done = session.Tick(*world, sink, /*chunkBudget=*/8);
    ++ticks;
  }
  Check(done && !session.Active && session.SaveError().empty(),
        "Cooperative Save finishes cleanly with no error");
  Check(fs::exists(dir.Path / "world_data.json"),
        "Cooperative Save writes world_data.json");

  // 2) BeginCreate + Cancel cleans up active session cleanly
  session.BeginCreate(*world, "cancel_test", /*prepare_visuals=*/false);
  Check(session.Active && session.Kind == cutum::WorldCoopKind::Create,
        "BeginCreate activates Create cooperative session");
  session.Cancel();
  Check(!session.Active && !session.BlocksStreamingTick(),
        "Cancel deactivates session and unblocks streaming");
}

} // namespace

int RunCooperativeWorldOpsTests()
{
  Failures = 0;
  TestStrategyRegistryAndQaHook();
  TestQuarantineServiceRules();
  TestSaveAndLoadAndCancelLifecycle();
  return Failures;
}

} // namespace cutum_test
