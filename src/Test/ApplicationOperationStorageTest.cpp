#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Test/RootSourceGlContext.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Widgets/GuiListView.h"
#include "Test/OrdinaryNewObservation.h"
#include "Core/Memory/CreaturePoseStorage.h"
#include "Test/ApplicationOperationStorageFixture.h"
#include "App/ApplicationActionLifetime.h"
#include "App/PackRebuildCaller.h"
#include "App/CatalogRebuildProfile.h"
#include "WorldGen/Core/CatalogLoaderCalls.h"
#include "Blocks/BlockRegistry.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/UiPump.h"
#include "WorldGen/Core/SettingsTextBudget.h"
#include <thread>
#include "Test/GuiContextStorageFixture.h"
#include "Test/GuiGpuStorageFixture.h"
#include "Test/PreviewGpuStorageFixture.h"
#include "Test/ActorGpuStorageFixture.h"
#include "Test/GeometryGpuStorageFixture.h"
#include "Test/EffectsGpuStorageFixture.h"
#include "Test/FlightCaptureCpuStorageFixture.h"
#include "Test/ComputeGpuStorageFixture.h"
#include "Test/MainMenuStorageFixture.h"
#include "Test/InGameHudStorageFixture.h"
#include "Test/ConsoleStorageFixture.h"
#include "Test/PlayerWindowStorageFixture.h"
#include "Test/CharacterPageStorageFixture.h"
#include "Test/PaletteGridStorageFixture.h"
#include "Test/PaletteShellStorageFixture.h"
#include "Test/IconLifecycleFixture.h"
#include "Test/CharacterSnapshotStorageFixture.h"
#include "Test/CraftingStorageFixture.h"
#include "Test/AnvilStorageFixture.h"
#include "Test/WorldGenPaletteStorageFixture.h"
#include "Test/SharedContentPreviewStorageFixture.h"
#include "Test/ObjectIconStorageFixture.h"
#include "Test/InventoryIconServiceStorageFixture.h"
#include "Test/CreatureItemIconStorageFixture.h"
#include "Test/SharedVisualSourceStorageFixture.h"
#include "Test/VisualLoaderSourceFixture.h"
#include "Test/SharedTextureSourceStorageFixture.h"
#include "Test/InventoryIconCodecFixture.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include <fstream>
#include <iostream>
namespace {
// Independent original capture declarations preserve the pre-change ABI and
// copy/move traits;these lambdas never run and contain no production logic.
void CheckOriginalCaptureTypes(cutum::UNewWorldScreen *owner,const cutum::WorldRunnerRequest &input){
  const cutum::ProceduralSettings settings=input.settings;auto packs=input.packs;const auto view=input.view;const auto gameMode=input.gameMode;const auto difficulty=input.difficulty;
  const auto create=[owner,settings,packs,view,gameMode,difficulty](){};
  const std::string worldName=input.worldName;cutum::ULoadWorldScreen *load_owner=nullptr;const auto load=[load_owner,worldName](){};
  static_assert(sizeof(create)==sizeof(cutum::CreateWorldMenuAction));static_assert(sizeof(load)==sizeof(cutum::LoadWorldMenuAction));
  static_assert(std::is_nothrow_move_constructible_v<decltype(create)> ==std::is_nothrow_move_constructible_v<cutum::CreateWorldMenuAction>);
  static_assert(std::is_nothrow_move_constructible_v<decltype(load)> ==std::is_nothrow_move_constructible_v<cutum::LoadWorldMenuAction>);
}

nlohmann::json CheckGuiContextRequests()
{
  using namespace cutum;
  using gui_context_fixture::Require;
  auto lifecycle = gui_context_fixture::RunLifecycle();
  size_t prefixes = 0;
  {
    UGuiContext cold;
    observation::Scope observed;
    Require(!cold.Initialize({}, {}), "renderer initialization rejects absent shader manager");
    prefixes = observation::State.attempts;
    Require(prefixes && !observation::State.live && !cold.InspectOwnedStorage().renderer_bytes,
            "failed renderer initialization retires ordinary allocations");
  }
  for (size_t n = 0; n < prefixes; ++n)
  {
    UGuiContext cold;
    observation::Scope observed(n);
    bool refused = false;
    try { cold.Initialize({}, {}); }
    catch (const std::bad_alloc &) { refused = true; }
    Require(refused && !observation::State.live && cold.InspectOwnedStorage().supported &&
                !cold.InspectOwnedStorage().router_bytes,
            "each GUI initialization allocation refusal leaves a cold context");
  }

  auto shaders = std::make_shared<UShaderManager>();
  auto context = std::make_unique<UGuiContext>();
  Require(context->Initialize(shaders, {}), "GUI ordinary observation initializes");
  gui_context_fixture::AttachProgressScreen(*context);
  auto &renderer = context->GetRenderer();
  const GuiRect rect{0, 0, 16, 16};
  const glm::vec4 color{1.f};
  renderer.BeginFrame(320, 240);
  renderer.DrawFilledRect(rect, color);
  renderer.EndFrame();

  GuiContextStorage grown, cleared, stopped;
  size_t notifications = 0, observed_requests = 0;
  const auto listener = [&](const GuiMetrics &metrics) {
    if (metrics.Scale == 1.25f)
      ++notifications;
  };
  {
    observation::Scope observed;
    for (size_t n = 0; n < 128; ++n)
      context->AddMetricsChangedListener(listener);
    auto full = context->InspectOwnedStorage();
    while (full.listeners < full.listener_capacity)
    {
      context->AddMetricsChangedListener(listener);
      full = context->InspectOwnedStorage();
    }
    Require(!full.supported && full.listeners >= 128 && full.listener_bytes == observation::State.live,
            "actual metric listener slots match independent ordinary requests");
    const auto attempts = observation::State.attempts;
    observation::State.fail_after = attempts;
    bool refused = false;
    try { context->AddMetricsChangedListener(listener); }
    catch (const std::bad_alloc &) { refused = true; }
    const auto refused_snapshot = context->InspectOwnedStorage();
    Require(refused && refused_snapshot.listeners == full.listeners &&
                refused_snapshot.listener_bytes == full.listener_bytes &&
                observation::State.attempts == attempts + 1 && observation::State.live == full.listener_bytes,
            "listener growth refusal keeps all previously registered listeners and slots");
    observation::State.fail_after = SIZE_MAX;
    context->AddMetricsChangedListener(listener);
    const std::array<size_t, 16> capture{};
    context->AddMetricsChangedListener([capture, &notifications](const GuiMetrics &) {
      notifications += capture[0];
    });
    const auto opaque = context->InspectOwnedStorage();
    Require(!opaque.supported && observation::State.live > opaque.listener_bytes,
            "an opaque listener can hold memory outside measured slots");
    context->ApplyUiScale(1.25f);
    Require(notifications == full.listeners + 1, "all registered inline listeners receive metrics after retry");
    context->ClearMetricsChangedListeners();
    cleared = context->InspectOwnedStorage();
    Require(cleared.supported && !cleared.listeners && cleared.listener_bytes == opaque.listener_bytes &&
                cleared.listener_bytes == observation::State.live,
            "clearing metrics callbacks retires their allocations and retains the slot vector");

    Require(context->RouteKey({GLFW_KEY_TAB}), "GUI observation creates actual focus order");
    renderer.BeginFrame(320, 240);
    for (size_t n = 0; n < 250; ++n)
    {
      renderer.PushClipRect(rect);
      renderer.DrawFilledRect(rect, color);
    }
    const auto before_query = observation::State.attempts;
    observation::State.fail_after = before_query;
    grown = context->InspectOwnedStorage();
    observed_requests = observation::State.live;
    Require(grown.supported && grown.focus_entries == 2 && grown.focus_bytes &&
                grown.vertex_bytes > 4096 && grown.clip_bytes >= 250 * sizeof(GuiRect) &&
                grown.listener_bytes + grown.focus_bytes + grown.vertex_bytes + grown.clip_bytes == observed_requests &&
                observation::State.attempts == before_query,
            "passive GUI backing query is allocation-free and matches the independent live requests");
    observation::State.fail_after = SIZE_MAX;
    renderer.EndFrame();
    context->Shutdown();
    stopped = context->InspectOwnedStorage();
    Require(stopped.supported && !stopped.vertex_bytes && !stopped.clip_bytes &&
                observation::State.live == stopped.listener_bytes + stopped.focus_bytes,
            "GUI shutdown retires renderer staging and clears focus slots");
    context.reset();
    Require(!observation::State.live && !observation::State.blocks,
            "GUI context destruction retires all observed backing");
  }
  return {{"status", "PASS"}, {"lifecycle", std::move(lifecycle)},
          {"ordinary_before_shutdown", GuiContextStorageJson(grown)},
          {"ordinary_after_shutdown", GuiContextStorageJson(stopped)},
          {"cleared_listener_bytes", cleared.listener_bytes}, {"observed_requests", observed_requests},
          {"notifications", notifications}, {"initialization_refusal_prefixes", prefixes},
          {"listener_growth_refusal", true}, {"opaque_listener_rejected", true}, {"retired", true}};
}

nlohmann::json CheckWorldProgressRequests(cutum::UApplication &app)
{
  using namespace cutum;
  using gui_context_fixture::Require;
  using Probe = ApplicationOperationSourceProbe;
  auto &context = app.GetGui();
  auto shaders = std::make_shared<UShaderManager>();
  Require(context.Initialize(shaders, {}), "progress screen storage fixture initializes GUI");
  const auto active_screen = [&]() -> UWorldProgressScreen & {
    auto *screen = dynamic_cast<UWorldProgressScreen *>(context.GetScreen());
    Require(screen && screen == Probe::Progress(app), "actual application progress alias refers to attached screen");
    return *screen;
  };
  const auto observe = [&]() { return active_screen().InspectOwnedStorage(context, &app); };
  const auto install = [&]() {
    active_screen().SetFailureActions(ApplicationScheduleRetrySaveAction{&app},
                                      ApplicationScheduleShowMenuAction{&app});
  };
  ProgressSnapshot busy, failed;
  busy.kind = WorldOperationKind::Save;
  busy.active = true;
  busy.message.assign(1200, 'p');
  busy.subDone = 7;
  busy.subTotal = 21;
  failed.kind = WorldOperationKind::Save;
  failed.succeeded = false;
  failed.errorMessage = "Save test data: " + std::string(8300, 'x');
  Probe::ShowProgress(app);
  active_screen().ApplySnapshot(failed); // warm locale and text wrapping infrastructure
  Probe::DetachProgress(app);

  WorldProgressScreenStorage built, working, error, recovered;
  size_t build_attempts = 0, build_peak = 0, peak = 0;
  {
    observation::Scope scope;
    const auto check = [&]() {
      const auto source = observe();
      Require(source.supported && source.widgets == 8 && source.requested == observation::State.live,
              "progress subtree matches independent ordinary requests");
      return source;
    };
    Probe::ShowProgress(app);
    built = check();
    build_attempts = observation::State.attempts;
    build_peak = observation::State.peak;
    active_screen().ApplySnapshot(busy);
    working = check();
    install();
    active_screen().ApplySnapshot(failed);
    error = check();
    Require(error.text_bytes > 16000 && error.callback_present[0] && error.callback_present[1] &&
                !error.callback_bytes && !active_screen().InspectOwnedStorage(context, nullptr).supported,
            "typed failure controls borrow the application and long failure text is counted");
    observation::State.fail_after = observation::State.attempts;
    const auto no_alloc = observe();
    Require(no_alloc.supported && no_alloc.requested == error.requested,
            "progress storage passive query succeeds under allocation refusal");
    observation::State.fail_after = SIZE_MAX;
    active_screen().ApplySnapshot(busy);
    recovered = check();
    peak = observation::State.peak;
    Probe::DetachProgress(app);
    Require(!observation::State.live && !observation::State.blocks && !Probe::Progress(app),
            "application detaching progress retires both widgets and owned text");
  }
  for (size_t n = 0; n < build_attempts; ++n)
  {
    observation::Scope scope(n);
    bool refused = false;
    try { Probe::ShowProgress(app); }
    catch (const std::bad_alloc &) { refused = true; }
    Require(refused && !Probe::Progress(app) && !context.GetScreen() &&
                context.InspectOwnedStorage().bindings_match && !observation::State.live,
            "each progress construction refusal clears the unpublished application binding");
    observation::State.fail_after = SIZE_MAX;
    Probe::ShowProgress(app);
    Require(observe().supported && observe().requested == observation::State.live,
            "same progress construction succeeds after allocation refusal");
    Probe::DetachProgress(app);
    Require(!observation::State.live && !observation::State.blocks, "progress retry retires all requests");
  }

  Probe::ShowProgress(app);
  install();
  const auto &slots = active_screen().GetRoot()->GetChildren().front()->GetChildren();
  auto &retry = static_cast<UGuiButton &>(*slots[4]);
  auto &back = static_cast<UGuiButton &>(*slots[5]);
  AllocatorSourcePhase phase(NewRootStorageEpoch(), 1);
  Require(retry.Activate() && app.InspectOperationStorage(phase, true).actions[0].kind ==
                                ApplicationActionKind::RetrySave,
          "retry button schedules typed save work");
  Require(back.Activate() && app.InspectOperationStorage(phase, true).actions[0].kind ==
                               ApplicationActionKind::ShowMenu,
          "back button schedules the typed menu action");
  Probe::Clear(app);
  const std::array<char, 128> capture{};
  active_screen().SetFailureActions([capture] { (void)capture; }, {});
  Require(!observe().supported && observe().bindings_match && !app.InspectWidgetCallbacks(phase).supported,
          "opaque button handler remains unsupported");
  slots[0]->AddChild(std::make_unique<UGuiWidget>());
  Require(!observe().bindings_match, "unexpected nested widget prevents complete subtree census");
  Probe::DetachProgress(app);
  WorldProgressScreenStorage folder_choice;
  {
    observation::Scope scope;
    Probe::ShowProgress(app);
    active_screen().SetFailureActions(ApplicationScheduleRetrySaveAction{&app},
        ApplicationScheduleShowMenuAction{&app}, ApplicationScheduleChooseSaveFolderAction{&app});
    folder_choice = observe();
    const auto joined = app.InspectWidgetCallbacks(phase);
    Require(joined.supported && joined.attached && joined.progressActions == 3 &&
                joined.bytes[ApplicationWidgetCallbacks::Progress] == folder_choice.callback_bytes,
            "progress callbacks are distinct from deferred application actions");
    Require(folder_choice.supported && folder_choice.widgets == 9 &&
                folder_choice.callback_present[2] && folder_choice.requested == observation::State.live,
            "save-folder choice adds one button and accounts for its live storage");
    auto &button = static_cast<UGuiButton &>(
        *active_screen().GetRoot()->GetChildren().front()->GetChildren()[6]);
    Require(button.Activate() && app.InspectOperationStorage(phase, true).actions[0].kind ==
                                     ApplicationActionKind::ChooseSaveFolder,
            "save-folder choice schedules one typed action");
    Probe::Clear(app);
    Probe::DetachProgress(app);
    Require(!observation::State.live, "save-folder controls retire with the screen");
  }
  context.Shutdown();
  return {{"status", "PASS"}, {"built", WorldProgressStorageJson(built)},
          {"working", WorldProgressStorageJson(working)}, {"failure", WorldProgressStorageJson(error)},
          {"recovered", WorldProgressStorageJson(recovered)}, {"build_peak", build_peak}, {"peak", peak},
          {"build_refusal_prefixes", build_attempts}, {"opaque_and_tree_controls", true},
          {"scheduled_actions", true}, {"widget_join", true}, {"save_folder_choice", WorldProgressStorageJson(folder_choice)},
          {"retired", true}};
}
}
static nlohmann::json CheckDeathScreenRequests(cutum::UApplication &app)
{
  using namespace cutum;
  using Probe = ApplicationOperationSourceProbe;
  using gui_context_fixture::Require;
  using Json = nlohmann::json;

  size_t buildAttempts{}, rebuildAttempts{}, rebuildPeak{};
  DeathScreenStorage cold, expanded, rebuilt;
  const std::string cause(2048, 'r');
  UGuiContext foreignContext;
  {
    observation::Scope epoch;
    auto &screen = Probe::BuildDeath(app);
    buildAttempts = observation::State.attempts;
    cold = app.InspectDeathScreenStorage();
    Require(cold.supported && cold.present && !cold.visible && cold.widgets == 6 &&
                !cold.callback_bytes && cold.requested == observation::State.live,
            "death overlay initial ownership equality");
    Require(!screen.InspectOwnedStorage(foreignContext, app).supported,
            "death overlay rejects foreign GUI context");
    screen.SetHardcore(true);
    screen.SetCause(cause);
    expanded = app.InspectDeathScreenStorage();
    Require(expanded.supported && expanded.hardcore && expanded.text_bytes > 2048 &&
                expanded.requested == observation::State.live,
            "death overlay long caption ownership equality");

    const auto before = observation::State.attempts;
    observation::State.fail_after = before;
    const auto passive = app.InspectDeathScreenStorage();
    Require(passive.supported && observation::State.attempts == before,
            "death overlay census allocates nothing");
    observation::State.fail_after = SIZE_MAX;

    screen.Build(app.GetGui());
    rebuildAttempts = observation::State.attempts - before;
    rebuildPeak = observation::State.peak;
    rebuilt = app.InspectDeathScreenStorage();
    Require(rebuilt.supported && rebuilt.requested == observation::State.live &&
                rebuildPeak >= expanded.requested + rebuilt.requested - rebuilt.screen_bytes,
            "death overlay rebuild measures old and new tree overlap");

    size_t unknownCalls{};
    auto *respawn = static_cast<UGuiButton *>(screen.GetRoot()->GetChildren()[2].get());
    respawn->SetOnClick([&unknownCalls, data = std::array<char, 1024>{}] {
      unknownCalls += 1 + data[0];
    });
    const auto opaque = app.InspectDeathScreenStorage();
    Require(!opaque.supported && opaque.bindings_match && opaque.callback_present[0] &&
                !opaque.callback_supported[0] && !unknownCalls,
            "death overlay rejects opaque callback without executing it");
    Probe::RetireDeath(app);
    Require(!observation::State.live && !observation::State.blocks,
            "death overlay destruction retires widget, text and callback allocations");
  }

  for (size_t prefix = 0; prefix < buildAttempts; ++prefix)
  {
    observation::Scope epoch(prefix);
    bool refused = false;
    try { Probe::BuildDeath(app); }
    catch (const std::bad_alloc &) { refused = true; }
    observation::State.fail_after = SIZE_MAX;
    Require(refused && !app.InspectDeathScreenStorage().present && !observation::State.live,
            "refused death overlay never publishes a partial tree");
    Probe::BuildDeath(app);
    const auto retry = app.InspectDeathScreenStorage();
    Require(retry.supported && retry.requested == observation::State.live,
            "death overlay retries the same build after allocation refusal");
    Probe::RetireDeath(app);
    Require(!observation::State.live && !observation::State.blocks,
            "death overlay creation retry retires all requests");
  }
  for (size_t prefix = 0; prefix < rebuildAttempts; ++prefix)
  {
    observation::Scope epoch;
    auto &screen = Probe::BuildDeath(app);
    screen.SetHardcore(true);
    screen.SetCause(cause);
    const auto *oldRoot = screen.GetRoot();
    const auto oldBytes = observation::State.live;
    observation::State.fail_after = observation::State.attempts + prefix;
    bool refused = false;
    try { screen.Build(app.GetGui()); }
    catch (const std::bad_alloc &) { refused = true; }
    observation::State.fail_after = SIZE_MAX;
    const auto intact = app.InspectDeathScreenStorage();
    Require(refused && intact.supported && screen.GetRoot() == oldRoot &&
                intact.requested == oldBytes && oldBytes == observation::State.live &&
                static_cast<const UGuiLabel &>(*oldRoot->GetChildren()[1]).GetText() == cause,
            "refused death overlay rebuild keeps old tree, aliases and cause");
    screen.Build(app.GetGui());
    const auto retry = app.InspectDeathScreenStorage();
    Require(retry.supported && retry.requested == observation::State.live,
            "death overlay rebuild retry owns the replacement tree");
    Probe::RetireDeath(app);
    Require(!observation::State.live && !observation::State.blocks,
            "death overlay rebuild retry retires all requests");
  }

  return Json{{"status", "PASS"}, {"cold", DeathScreenStorageJson(cold)},
              {"expanded", DeathScreenStorageJson(expanded)}, {"rebuilt", DeathScreenStorageJson(rebuilt)},
              {"build_refusal_prefixes", buildAttempts}, {"rebuild_refusal_prefixes", rebuildAttempts},
              {"rebuild_peak", rebuildPeak}, {"passive_allocate0", true},
              {"opaque_callback_rejected", true}, {"retired", true}};
}

static void CheckDeathScreenActions()
{
  using namespace cutum;
  using Probe = ApplicationOperationSourceProbe;
  using gui_context_fixture::Require;
  auto world = std::make_shared<UWorld>(nullptr, nullptr);
  UApplication app(nullptr, world, nullptr, nullptr, nullptr, nullptr, nullptr);
  Require(app.GetGui().Initialize(std::make_shared<UShaderManager>(), {}),
          "death overlay action fixture initializes the menu renderer");
  Probe::SetGameState(app);
  world->SetDifficulty(WorldDifficulty::Normal);
  auto &initial = Probe::BuildDeath(app);
  world->SetPlayerDead(true);
  Probe::UpdateDeath(app);
  initial.OnViewportChanged(1024, 768);
  Require(initial.GetRoot()->GetBounds().X == 332 && initial.BlocksGameInput(),
          "death overlay is centered on viewport change and blocks game input");
  const auto oldRespawn = initial.GetRoot()->GetChildren()[2]->GetBounds();
  Require(app.RouteMouseButton(0, true, oldRespawn.X + 10, oldRespawn.Y + 10),
          "death overlay captures respawn press");
  auto &screen = Probe::BuildDeath(app);
  app.RouteMouseButton(0, false, oldRespawn.X + 10, oldRespawn.Y + 10);
  Require(world->IsPlayerDead(), "replacement drops old death overlay pointer capture");

  const auto click = [&](size_t index) {
    const auto bounds = screen.GetRoot()->GetChildren()[index]->GetBounds();
    Require(app.RouteMouseButton(0, true, bounds.X + 10, bounds.Y + 10) &&
                app.RouteMouseButton(0, false, bounds.X + 10, bounds.Y + 10),
            "death overlay dispatches through real application input routing");
  };
  Probe::UpdateDeath(app);
  click(2);
  Require(!world->IsPlayerDead() && !screen.BlocksGameInput(),
          "normal mode respawn clears the overlay and death state");

  world->SetPlayerDead(true);
  Probe::UpdateDeath(app);
  click(3);
  Probe::UpdateDeath(app);
  Require(world->IsPlayerDead() && !screen.BlocksGameInput() &&
              !app.AllowsWorldMousePlacement(),
          "spectator overlay stays closed while the character remains dead");

  world->SetPlayerDead(false);
  Probe::UpdateDeath(app);
  world->SetDifficulty(WorldDifficulty::Hardcore);
  world->SetHardcoreDead(true);
  Probe::UpdateDeath(app);
  Require(screen.BlocksGameInput() && !screen.GetRoot()->GetChildren()[2]->IsVisible() &&
              screen.GetRoot()->GetChildren()[4]->IsVisible(),
          "hardcore overlay offers menu and hides respawn");
  click(4);
  AllocatorSourcePhase phase(NewRootStorageEpoch(), 1);
  const auto queued = app.InspectOperationStorage(phase, true).actions[0];
  Require(Probe::IsInGame(app) && queued.Supported() &&
              queued.kind == ApplicationActionKind::ReturnMenu,
          "death overlay defers menu transition until after the input dispatch");
  phase.Close();
  Probe::ExecutePending(app);
  const auto inMenu = app.InspectDeathScreenStorage();
  Require(!Probe::IsInGame(app) && inMenu.present && inMenu.supported && !inMenu.visible &&
              app.InspectMainMenuStorage().present,
          "executed death menu action hides retained overlay and opens main menu");
}

int main(int argc,char **argv){
  using namespace cutum;using Json=nlohmann::json;const auto require=[](bool b,const char *s){if(!b)throw std::runtime_error(s);};
  try{
    if (argc == 3 && std::string(argv[1]) == "--pose-storage")
    {
      if (std::filesystem::exists(argv[2])) return 2;
      std::array<size_t, 4> live{};
      {
        observation::Scope watch;
        ResolvedCreatureAppearance a;
        BoneSkeletonPose pose;
        auto check = [&](size_t i, const ResolvedCreatureAppearance *copy = nullptr) {
          auto before = observation::Snapshot();
          StlSourceStorage storage;
          MeasureAppearanceBacking(a, storage);
          MeasurePoseBacking(pose, storage);
          if (copy) MeasureAppearanceBacking(*copy, storage);
          require(storage.bytes.supported && storage.bytes.requested == before.live &&
                  observation::Snapshot().attempts == before.attempts, "pose backing mismatch");
          live[i] = before.live;
        };
        check(0);
        a.appearanceKey.assign(5120, 'a');
        a.effectiveSkinId = a.geometryFileOverride = a.defaultTextureKey =
            a.visualBackend = a.textureLayout = std::string(64, 'b');
        a.Parts.resize(32);
        for (auto &part : a.Parts)
          part.partId = part.textureAssetKey = part.baseTextureAssetKey =
              part.LimbKind = part.LimbAxis = std::string(48, 'p');
        for (int i = 0; i < 80; ++i)
        {
          auto key = std::string(32, 'k') + std::to_string(i);
          a.skinTextureOverrides[key] = std::string(80, 'v');
          pose.bones.try_emplace(key);
        }
        check(1);
        {
          auto copy = a;
          check(2, &copy);
        }
        pose.bones.clear();
        a.Parts.clear();
        a.skinTextureOverrides.clear();
        check(3);
      }
      require(!observation::Snapshot().live && live[0] < live[3] && live[3] < live[1] &&
              live[1] < live[2], "pose backing retirement");
      std::ofstream output(argv[2]);
      output << Json{{"status","PASS"},{"live",live}}.dump() << std::endl;
      return output ? 0 : 1;
    }
    if(argc==3&&std::string(argv[1])=="--world-dialog-retirement") {
      if(std::filesystem::exists(argv[2]))return 2;
      RootSourceGlContext gl;
      struct Host final : UApplication
      {
        Host():UApplication(nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr) {}
        std::vector<std::string> worlds{std::string(120,'w')};
        std::string pack="fixture_primary_world_generation";
        std::string loaded,created;
        size_t cancels{};
        mutable size_t peeks{};
        void ReturnToMainMenu() override {++cancels;}
        size_t calls{};
        void RefreshWorldList() override {}
        const std::vector<std::string> &GetWorldNames() const override {return worlds;}
        std::vector<std::string> PeekWorldResourcePacks(const std::string &) const override {++peeks;return {pack};}
        ProceduralSettings LoadProceduralTemplate() const override {return {};}
        std::vector<InstalledPackInfo> ListInstalledResourcePacks() const override
        {
          InstalledPackInfo entry;
          entry.Id=pack;
          entry.DisplayName=pack;
          entry.Role=WorldgenRole::Primary;
          return {entry};
        }
        ResourcePackSelection GetDefaultResourcePackSelection() const override {return {{pack},{},pack};}
        void LoadSelectedWorld(const std::string &name) override {++calls;loaded=name;}
        void CreateNewWorldWithSettings(const ProceduralSettings &,const ResourcePackSelection &packs,
            const WorldViewSettings &,WorldGameMode,WorldDifficulty) override
        {
          ++calls;
          if (packs.Primary.size()==1 && packs.WorldgenOwner==packs.Primary.front()) created=packs.WorldgenOwner;
        }
      } app;
      auto &gui=app.GetGui();
      auto shaders=std::make_shared<UShaderManager>();
      require(gui.Initialize(shaders,{}),"dialog context");
      AllocatorSourcePhase phase(NewRootStorageEpoch(),1);
      Json receipt=Json::array();
      const auto attach=[&](IUGuiMenuHost *host) {
        gui.SetScreen(std::make_unique<ULoadWorldScreen>(host));
        return gui.GetScreen()->GetRoot()->GetChildren().at(0)->GetChildren().at(1).get();
      };
      const auto list=[](UGuiWidget *frame) -> UGuiListView & {
        return dynamic_cast<UGuiListView&>(*frame->GetChildren().at(0)->GetChildren().at(0));
      };
      const auto footer=[](UGuiWidget *frame,size_t i) -> UGuiButton & {
        return dynamic_cast<UGuiButton&>(*frame->GetChildren().at(i));
      };
      const auto inspect=[&] {return app.InspectWidgetCallbacks(phase);};
      const auto checkAttached=[&] {
        const auto peeks=app.peeks;
        const auto row=inspect();
        require(row.supported && row.attached && row.menuActions==3 &&
                row.present==(1u<<ApplicationWidgetCallbacks::Menu) &&
                row.total==row.bytes[ApplicationWidgetCallbacks::Menu] &&
                app.peeks==peeks && !app.calls && !app.cancels,"passive load dialog callbacks");
      };
      auto saved=std::move(app.worlds);
      app.worlds.clear();
      auto *frame=attach(&app);
      checkAttached();
      require(!footer(frame,1).Activate(),"no load with empty list");
      app.worlds=std::move(saved);
      app.worlds.push_back("second");
      frame=attach(&app);
      checkAttached();
      const auto peeks=app.peeks;
      require(list(frame).OnKey({GuiKey::Down}) && list(frame).GetSelectedIndex()==1 &&
              app.peeks==peeks+1,"selected world updates subtitle");
      require(footer(frame,2).Activate() && app.cancels==1,"cancel returns to menu");
      bool invoked=false;
      list(frame).SetOnSelectionChanged([&](int){invoked=true;});
      require(!inspect().supported,"opaque selection rejected");
      footer(attach(&app),1).SetOnClick([&]{invoked=true;});
      require(!inspect().supported,"opaque load rejected");
      footer(attach(&app),2).SetOnClick({});
      require(!inspect().supported,"absent cancel rejected");
      list(attach(&app)).AddChild(std::make_unique<UGuiButton>(&gui.GetTheme(),"extra"));
      require(!inspect().supported && !invoked,"unexpected nested button rejected passively");
      Host other;
      attach(&other);
      require(!inspect().supported,"reject unrelated host");
      gui.SetScreen(nullptr);
      require(inspect().supported && !inspect().menuActions && !inspect().attached,"load dialog retired");
      const auto attachCreate=[&](IUGuiMenuHost *host) {
        gui.SetScreen(std::make_unique<UNewWorldScreen>(host));
        return gui.GetScreen()->GetRoot()->GetChildren().at(0)->GetChildren().at(0).get();
      };
      const auto body=[](UGuiWidget *dialog) {
        return dynamic_cast<UGuiScrollView&>(*dialog->GetChildren().at(0)).Content().GetChildren().at(0).get();
      };
      const auto findControl=[](auto &self,UGuiWidget *node,auto *example)->decltype(example) {
        if (auto *match=dynamic_cast<decltype(example)>(node)) return match;
        for (const auto &child:node->GetChildren())
          if (auto *match=self(self,child.get(),example)) return match;
        return nullptr;
      };
      frame=attachCreate(&app);
      const auto basic=inspect();
      require(basic.supported && basic.attached && basic.menuActions==99 &&
              basic.present==(1u<<ApplicationWidgetCallbacks::Menu) && basic.total==0,
              "all creation form and slider captures inline");
      auto *tabs=findControl(findControl,body(frame),static_cast<UGuiTabBar*>(nullptr));
      require(tabs && tabs->GetActiveTab()==0,"basic tab");
      const auto bounds=tabs->GetBounds();
      require(tabs->OnMouseDown({bounds.X+bounds.W*3/4,bounds.Y+1}) && tabs->GetActiveTab()==1 &&
              inspect().supported && inspect().menuActions==basic.menuActions,"advanced tab");
      require(footer(frame,2).Activate() && app.cancels==2 && !app.calls,"cancel create");
      auto *field=findControl(findControl,body(attachCreate(&app)),static_cast<UGuiSliderField*>(nullptr));
      require(field && !field->IsVisible(),"hidden advanced field");
      footer(field,2).SetOnClick([&]{invoked=true;});
      require(!inspect().supported,"hidden reset handler rejected");
      auto *pack=findControl(findControl,body(attachCreate(&app)),static_cast<UGuiCheckList*>(nullptr));
      require(pack,"pack control");
      pack->SetOnChanged([&]{invoked=true;});
      require(!inspect().supported,"unknown pack handler rejected");
      body(attachCreate(&app))->AddChild(std::make_unique<UGuiButton>(&gui.GetTheme(),"extra"));
      require(!inspect().supported && !invoked,"unmodeled creation button rejected");
      attachCreate(&other);
      require(!inspect().supported,"wrong creation host");
      gui.SetScreen(nullptr);
      require(inspect().supported && !inspect().menuActions,"creation dialog retired");
      for (bool create : {false,true})
      {
        if (create) gui.SetScreen(std::make_unique<UNewWorldScreen>(&app));
        else gui.SetScreen(std::make_unique<ULoadWorldScreen>(&app));
        require(inspect().supported && inspect().menuActions==(create?99:3),"recognized dialog");
        const auto find=[&](auto &self,UGuiWidget *widget)->UGuiButton* {
          auto *button=dynamic_cast<UGuiButton*>(widget);
          if (button && button->GetLabel()==(create?"Create":"Load")) return button;
          for (const auto &child:widget->GetChildren())
            if (auto *found=self(self,child.get())) return found;
          return nullptr;
        };
        auto *button=find(find,gui.GetScreen()->GetRoot());
        require(button && button->Activate(),"activate real dialog footer");
        const auto before=app.InspectOperationStorage(phase,true).actions[0];
        require(before.Supported() && before.Captured() &&
                before.kind==(create?ApplicationActionKind::CreateWorld:ApplicationActionKind::LoadWorld),
                "dialog posted a typed action");
        const auto expected=create?app.pack:app.worlds.front();
        gui.SetScreen(nullptr);
        if (create) app.pack="replacement";
        else app.worlds.front()="replacement";
        const auto pending=app.InspectOperationStorage(phase,true);
        const auto joined=ExecutingApplicationAction::Join(app,phase,pending,app.InspectStoredActionCallbacks(true));
        require(!gui.GetScreen() && pending.supported && joined &&
                pending.actions[0].target==before.target && pending.actions[0].captured==before.captured &&
                joined->captured==before.Captured() && joined->wrappers==before.callback.requests,
                "detached screen leaves the retained action and payload intact");
        const auto calls=app.calls;
        ApplicationOperationSourceProbe::ExecutePending(app);
        ApplicationOperationSourceProbe::ExecutePending(app);
        const auto retired=ExecutingApplicationAction::Read(app);
        const auto cleared=app.InspectOperationStorage(phase,true);
        require(app.calls==calls+1 && (create?app.created:app.loaded)==expected &&
                cleared.supported && !cleared.actions[0].callback.present &&
                retired && !retired->depth,"original selection delivered once after detach");
        receipt.push_back({{"create",create},{"captured",before.Captured()},{"delivered_once",true}});
      }
      phase.Close();
      gui.Shutdown();
      std::ofstream out(argv[2]);
      out<<Json{{"status","PASS"},{"cases",receipt},{"calls",app.calls},{"cancel",app.cancels},
                {"create_callbacks",basic.menuActions},{"create_rejections",4},{"advanced",true},
                {"load_callbacks",3},{"rejections",5},{"selection",true},{"passive",!invoked}}.dump(2);
      out.close();
      return out?0:2;
    }
    if(argc==3&&std::string(argv[1])=="--action-lifetime") {
      if(std::filesystem::exists(argv[2]))return 2;
      using Active=ExecutingApplicationAction;
      const auto empty=UBlockingWorkPump::ReadSource();
      bool nestedRejected=false,pumpThrew=false;
      UBlockingWorkPump::Install([&](const char *,float){
        nestedRejected=!UBlockingWorkPump::ReadSource().Current();
        throw std::bad_alloc{};
      },0);
      const auto foreign=UBlockingWorkPump::ReadSource();
      try { UBlockingWorkPump::Pump("fixture"); } catch (const std::bad_alloc &) { pumpThrew=true; }
      UBlockingWorkPump::Clear();
      require(pumpThrew && nestedRejected && !foreign.Current() && !empty.Current() &&
          UBlockingWorkPump::ReadSource().Current(),"progress handler lifetime");
      using Probe=ApplicationOperationSourceProbe;
      UApplication app(nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr);
      const auto input=ApplicationOperationFixtureRequest(2);
      AllocatorSourcePhase phase(NewRootStorageEpoch(),1);
      const auto join=[&] {
        return Active::Join(app,phase,app.InspectOperationStorage(phase,true),app.InspectStoredActionCallbacks(true));
      };
      size_t outer{},nested{},attempts{};
      size_t aliasChecks{},aliasBytes{};
      {
        observation::Scope epoch;
        auto createSlot=MakeApplicationActionFixture(5,app,input);
        Active first(createSlot,app);
        outer=observation::State.live;
        require(!createSlot&&outer>0&&join()&&join()->additional==outer,"create settings and pack ownership");
        {
          auto loadSlot=MakeApplicationActionFixture(6,app,input);
          Active second(loadSlot,app);
          nested=observation::State.live;
          const auto before=observation::State.attempts;
          observation::State.fail_after=before;
          const auto both=join();
          attempts=observation::State.attempts-before;
          observation::State.fail_after=SIZE_MAX;
          require(!loadSlot&&both&&both->depth==2&&nested>outer&&both->executing==nested&&
              both->additional==nested&&!both->wrappers&&!attempts,"nested load reads live allocation requests");
        }
        require(join()&&join()->depth==1&&join()->executing==outer&&observation::State.live==outer,"nested retirement");
      }
      require(!observation::State.live&&!observation::State.blocks&&join()&&!join()->depth,"last action released");
      bool unknown=false,threw=false,successor=false;
      Probe::SetPending(app,[&](){
        unknown=!join();
        Probe::SetPending(app,[&](){successor=true;});
        throw 42;
      });
      require(!join(),"unknown pending callback");
      try {Probe::ExecutePending(app);} catch(int value){threw=value==42;}
      require(unknown&&threw&&Active::Read(app)&&!Active::Read(app)->depth,"exception unwinds execution");
      Probe::ExecutePending(app);
      require(successor&&join()&&!join()->additional,"successor survives unwind");
      Probe::SetPending(app,ApplicationShowMenuAction{&app});
      const auto stored=app.InspectOperationStorage(phase,true);
      auto rows=app.InspectStoredActionCallbacks(true);
      require(join()&&join()->wrappers==stored.Wrappers()&&!join()->additional,"stored wrapper counted once");
      ++rows.rows[static_cast<size_t>(MemberCallbackCell::PendingAction)].requests;
      require(!Active::Join(app,phase,stored,rows),"mismatched row");
      AllocatorSourcePhase other(NewRootStorageEpoch(),1);
      require(!Active::Join(app,other,stored,app.InspectStoredActionCallbacks(true)),"stale phase");
      other.Close();phase.Close();
      require(!join(),"closed phase");
      Probe::Clear(app);
      std::array<size_t,6> registryChecks{};
      {
        auto definitions=std::make_shared<UBlockDefinitionStorage>();
        auto emptyDefinitions=std::make_shared<UBlockDefinitionStorage>();
        std::unordered_map<BlockId,BlockDefinition> defs;
        std::unordered_map<std::string,BlockId> names;
        for (size_t i=1;i<=320;++i)
        {
          const auto id=static_cast<BlockId>(i);
          auto &value=defs[id];
          value.Id=id;
          value.Name=i<3 ? std::string(4096,'b') : std::string(64,'x')+std::to_string(i);
          names[value.Name]=id;
        }
        definitions->ReplaceAll(std::move(defs),std::move(names));
        observation::Scope measure;
        auto registry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        const auto start=observation::State.attempts;
        const auto original=registry->ReadMapSource();
        require(original.UniqueBytes()==observation::State.live && original.text>3*4096 &&
            observation::State.attempts==start,"actual unique registry and map source");
        observation::State.fail_after=start;
        bool refused=false;
        try { registry->Reload(); } catch (const std::bad_alloc &) { refused=true; }
        observation::State.fail_after=SIZE_MAX;
        require(refused && !registry->ReadMapSource().UniqueBytes(),"interrupted map declaration");
        registry->Reload();
        const auto retry=registry->ReadMapSource();
        require(retry.UniqueBytes()==observation::State.live && retry.text==original.text &&
            retry.revision>original.revision && retry.identity==original.identity,"registry retry accounting");
        registry->SetDefinitions(emptyDefinitions);
        registry->Reload();
        const auto cleared=registry->ReadMapSource();
        require(!cleared.text && cleared.UniqueBytes()==observation::State.live &&
            cleared.revision>retry.revision,"retained hash backing after reload");
        registryChecks={sizeof(UBlockRegistry),original.tables,original.text,original.token,
                        original.UniqueBytes(),cleared.UniqueBytes()};
        registry.reset();
        require(!observation::State.live && !observation::State.blocks,"registry last release");
      }
      unsigned constructionChecks{};
      size_t base{},copied{},grown{},worldBytes{},forwardedBytes{},idBytes{},loadBytes{},sharedJoin{},distinctJoin{};
      {
        observation::Scope epoch;
        ResourcePacksConfig config;
        config.DefaultPrimary.reserve(160);
        config.DefaultPrimary.emplace_back(5000,'d');
        config.DefaultSecondary.emplace_back(60,'s');
        config.DefaultEnabled.reserve(7);
        config.PlaceholderBackground.reserve(100);
        std::vector<std::string> enabled=config.DefaultPrimary,pendingIds=config.DefaultSecondary;
        ResourcePackSelection active{enabled,pendingIds,std::string(80,'o')},pending=active;
        ResourcePackSelection normalized=active;
        std::string lastKey(100,'l'),fingerprint(64,'f'),key(130,'k');
        lastKey.clear();
        MergeManifestAdmission phase;
        phase.supported=true;
        phase.compound=900;
        phase.input_extra=phase.input_manifests=700;
        const auto make=[&](const ResourcePackSelection &argument) {
          return PackRebuildCaller{config,enabled,pendingIds,active,pending,argument,
                                   normalized,lastKey,fingerprint,key};
        };
        base=observation::State.live;
        for(const auto *alias:{&active,&pending})
        {
          const auto row=make(*alias).Read(phase);
          require(row.supported&&row.alias&&!row.borrowed&&row.total==base+900,"core selection alias");
        }
        ResourcePackSelection argument=active;
        copied=observation::State.live;
        auto caller=make(argument);
        auto observer=caller.Observer();
        observer.before(observer.context,phase);
        require(!caller.Complete()&&caller.terms[0].total==copied+900&&
                caller.terms[0].borrowed==copied-base,"equal distinct selection");
        observer.after(observer.context,phase,true);
        normalized.Secondary.reserve(200);
        grown=observation::State.live;
        phase.phase=MergeManifestPhase::SortedCopy;
        observer.before(observer.context,phase);
        observer.after(observer.context,phase,true);
        require(caller.Complete()&&grown>copied&&caller.terms[1].total==grown+900,
                "second boundary reads retained capacity");
        auto extended=make(argument);
        auto worldEnabled=enabled;
        auto worldSelection=active;
        std::string worldFingerprint(100,'w');
        PackRebuildCaller::WorldPacks world{worldEnabled,worldSelection.Primary,
            worldSelection.Secondary,worldSelection.WorldgenOwner,worldFingerprint};
        extended.world=&world;
        worldBytes=observation::State.live-grown;
        auto exact=[&](ForwardedPackInputs outer,size_t expected) {
          extended.outer=outer;
          const auto row=extended.Read(phase);
          require(row.supported&&row.world==worldBytes&&row.forwarded==expected&&
                  row.total==grown+worldBytes+expected+phase.compound,"world and forwarded owners");
        };
        exact({},0);
        exact({&argument},0);
        exact({&active},0);
        exact({nullptr,&worldSelection.Primary,&worldFingerprint},0);
        exact({nullptr,&config.DefaultPrimary},0);
        exact({nullptr,&pendingIds},0);
        {
          auto incoming=argument;
          forwardedBytes=observation::State.live-grown-worldBytes;
          exact({&incoming},forwardedBytes);
        }
        {
          auto cli=worldEnabled;
          idBytes=observation::State.live-grown-worldBytes;
          exact({nullptr,&cli},idBytes);
          auto text=worldFingerprint;
          loadBytes=observation::State.live-grown-worldBytes-idBytes;
          exact({nullptr,nullptr,&text},loadBytes);
          exact({nullptr,&cli,&text},idBytes+loadBytes);
        }
        extended.outer={&argument,&enabled};
        require(!extended.Read(phase).supported,"incompatible forwarding routes");
        auto bad=make(argument);
        observer=bad.Observer();
        observer.before(observer.context,phase);
        require(bad.failed&&!bad.Complete(),"out of order");
        phase.phase=MergeManifestPhase::ActiveAssignment;
        auto aborted=make(argument);
        observer=aborted.Observer();
        observer.before(observer.context,phase);
        observer.after(observer.context,phase,false);
        require(aborted.failed&&!aborted.Complete(),"aborted assignment");
        {
          using Kind=CatalogBuildLifetime::Kind;
          CatalogThreadLifetime::Caller launcher;
          {
            struct TestPool {size_t n;size_t GetWorkerCount() const {return n;}};
            TestPool mesh{4},capture{1},replacement{4},large{9};
            CatalogRefreshPools cold;
            const auto epoch=cold.threads.epoch;
            auto warm=cold;
            warm.Pool("mesh",mesh,8);
            warm.Pool("capture",capture,1);
            warm.threads.epoch+=2;
            warm.threads.workers+=5;
            require(warm.Extends(cold,epoch) && warm.Extends(warm,epoch+2),"cold and warm mesh pools");
            auto bad=warm;
            bad.slots[0].pool=&replacement;
            require(!bad.Extends(warm,epoch+2) && !cold.Extends(warm,epoch+2),"replacement or retirement");
            bad=warm; ++bad.threads.epoch;
            require(!bad.Extends(cold,epoch),"unexpected launch");
            bad=warm; --bad.threads.workers;
            require(!bad.Extends(cold,epoch),"missing worker");
            bad=warm; --bad.threads.callers;
            require(!bad.Extends(cold,epoch),"lost caller");
            bad=cold; bad.Pool("mesh",large,8);
            require(!bad.Extends(cold,epoch),"unsupported worker count");
          }
          {
            using Source=CatalogLoaderCalls::Source;
            CatalogLoaderCalls calls(Source::Pipeline);
            CatalogLoaderCalls::Begin(Source::Pipeline);
            require(calls.Known() && calls.Count()==1,"cold pipeline");
            {
              CatalogLoaderCalls nested(Source::Creature);
              require(!nested.Known() && !calls.Known(),"nested loader");
            }
          }
          {
            CatalogLoaderCalls models(CatalogLoaderCalls::Source::Creature);
            CatalogLoaderCalls::Begin(CatalogLoaderCalls::Source::Pipeline);
            require(!models.Known() && !models.Count(),"unexpected pack");
          }
          for (unsigned trial=0;trial<8;++trial)
          {
            CatalogApplyEntry start;
            start.source=CatalogApplyEntry::Source::Members;
            start.builds=CatalogBuildLifetime::Read();
            start.threadEpoch=CatalogThreadLifetime::Read().epoch;
            const bool reuse=trial==7;
            auto probe=make(argument);
            auto watch=probe.Observer(&start);
            require(!start.MatchesConstruction(true,false),"no parent");
            {
              CatalogBuildLifetime apply(Kind::Apply);
              require(start.SoleApply(),"fresh apply");
              if (!reuse)
              {
                CatalogBuildLifetime child(trial==0 ? Kind::Pack : Kind::Merge);
                for (auto step:{MergeManifestPhase::ActiveAssignment,MergeManifestPhase::SortedCopy})
                {
                  phase.phase=step;
                  watch.before(watch.context,phase);
                  if (trial==1) { CatalogBuildLifetime hidden(Kind::Managed); }
                  if (trial==2) { CatalogThreadLifetime::Launch(1); CatalogThreadLifetime::Retire(1); }
                  watch.after(watch.context,phase,trial!=3);
                }
                require(probe.Complete()==(trial>=4),"merge window");
              }
              if (trial==4) { CatalogBuildLifetime hidden(Kind::Pack); }
              if (trial>=4) require(start.MatchesApply(!reuse)==(trial!=4),"returned merge");
              if (trial==6)
              {
                { CatalogBuildLifetime load(Kind::Prefabs); }
                { CatalogBuildLifetime bind(Kind::Rebind); }
                for (unsigned pass=1;pass<=2;++pass)
                {
                  { CatalogBuildLifetime tex(Kind::Textures),publish(Kind::Publish); }
                  require(start.MatchesConstruction(false,true,1,1,pass),"texture publication");
                }
              }
            }
            const bool full=trial==6;
            require(start.MatchesConstruction(false,!reuse,full,full,full?2:0,true)==(trial>=3 && trial!=4),
                    "retired lifetime independent of assignment success");
            if (trial>=4 && !reuse) require(probe.boundaries==4,"four assignment boundaries");
            ++constructionChecks;
          }
        }
        auto stable=make(argument);
        const auto initial=stable.Storage();
        observer=stable.Observer();
        for (auto step:{MergeManifestPhase::ActiveAssignment,MergeManifestPhase::SortedCopy})
        {
          phase.phase=step;
          observer.before(observer.context,phase);
          observer.after(observer.context,phase,true);
        }
        CatalogApplyEntry entry;
        entry.profile.supplied_families=CatalogOwnerProfileBinding::AllFamilies;
        {
          using Transition=PackMergeTransition;
          entry.mergeOrigin={11,12,5,3,{12,0},{3,0}};
          entry.wrappers.caches=1;
          auto &bound=entry.profile.families[static_cast<size_t>(CatalogInputFamily::BlockMerge)];
          bound={40,0,true,false};
          BlockMergeInputFamilySnapshot first{};
          first.current.known=true;
          first.current.generation=6;
          first.current.kind=Transition::Kind::Primary;
          first.current.retained_payload_upper=50;
          first.cache_identity=12;
          first.cache.known=true;
          first.cache.generation=3;
          first.cache.structural_heap_upper=10;
          first.cache.pixel_heap_upper=20;
          auto next=first;
          next.current.kind=Transition::Kind::Worldgen;
          next.current.generation=7;
          auto incoming=first.cache;
          const auto prepare=[&](uintptr_t id=12) {
            return Transition::Prepare(entry,11,first,next,id,incoming);
          };
          const auto sharedCache=prepare();
          require(sharedCache.familyUpper==80 && sharedCache.cacheBytes==30,"shared placeholder");
          MergeManifestAdmission window{};
          window.registry=11;
          window.generation=7;
          window.entry_registry=50;
          window.prior_cache=window.input_cache=12;
          window.prior_generation=window.input_generation=3;
          window.cache_domain=30;
          require(sharedCache.Matches(window),"locked registry");
          ++window.generation;
          require(!sharedCache.Matches(window),"locked version drift");
          --window.generation;
          ++window.cache_domain;
          require(!sharedCache.Matches(window),"wrong cache sum");
          --window.cache_domain;
          ++window.input_cache;
          require(!sharedCache.Matches(window),"replaced cache");
          auto end=next;
          end.current.kind=Transition::Kind::Rebuild;
          require(!sharedCache.Committed(end),"missing successor");
          ++end.current.generation;
          require(sharedCache.Committed(end),"registry successor");
          ++first.current.generation;
          require(!prepare().familyUpper,"skipped primary");
          --first.current.generation;
          next.current.kind=Transition::Kind::Primary;
          require(!prepare().familyUpper,"wrong selection order");
          next.current.kind=Transition::Kind::Worldgen;
          require(!prepare(13).familyUpper,"unlisted incoming cache");
          entry.wrappers.caches=2;
          entry.mergeOrigin.caches[1]=13;
          entry.mergeOrigin.revisions[1]=3;
          incoming.pixel_heap_upper=60;
          require(prepare(13).familyUpper==150,"distinct retired and incoming cache");
          ++incoming.generation;
          require(!prepare(13).familyUpper,"cache revision drift");
          --incoming.generation;
          incoming.pixel_heap_upper=SIZE_MAX;
          require(!prepare(13).familyUpper,"cache overflow");
          incoming.pixel_heap_upper=60;
          require(prepare(13).cacheBytes==100,"fresh cache retry");
        }
        entry.publications={ {},{},10,20,30,true };
        entry.otherDefinitions=40;
        entry.callbacks=50;
        AllocatorSourcePhase packPhase(NewRootStorageEpoch(),1);
        const auto inspectPacks=[&] {
          return Active::Packs(app,app.InspectOperationStorage(packPhase,true));
        };
        const auto emptyPacks=inspectPacks();
        require(bool(emptyPacks),"empty action sources");
        entry.actionPacks=*emptyPacks;
        MergeRebuildOperationReceipt op;
        op.manifest_peak=900;
        op.input_extra=op.input_manifests=700;
        op.whole_upper=1200;
        op.prefix_peak=1000;
        op.coverage=MergeRebuildOperationReceipt::All;
        op.whole_supported=op.complete=op.prefix_supported=op.manifest_supported=true;
        entry.wrappers={1,1,10,2,2,1,20,30,40,50,0};
        entry.domain.resource_roots=10;
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"missing live publications");
        entry.live.known=true;
        entry.live.factories=7;
        entry.live.libraryFactory=4;
        entry.live.prefabFactory=32;
        entry.live.prefabCount=SIZE_MAX/32+1;
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"prefab factory overflow");
        entry.live.prefabCount=0;
        entry.live.packs=SIZE_MAX;
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"version sum overflow");
        entry.live.packs=0;
        entry.live.retiredPayload=1;
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"missing retired owner");
        entry.live.retiredPayload=0;
        auto invalidWrappers=entry.wrappers;
        invalidWrappers.caches=2;
        require(invalidWrappers.Total(11)==190 && !invalidWrappers.Total(10),"swapped placeholder identity count");
        invalidWrappers.cacheUnit=SIZE_MAX;
        require(!invalidWrappers.Total(11),"wrapper overflow");
        const auto shared=stable.Prepare(entry);
        sharedJoin=stable.JoinedUpper(shared,entry,op);
        require(shared.upper && shared.independentCpu==0 && shared.upper+op.Qualified()==sharedJoin,
                "shared preflight");
        {
          auto sample=entry;
          auto &history=sample.worldHistory;
          auto &binding=sample.profile;
          auto &domain=sample.domain;
          domain.worlds=domain.world_memos=1;
          domain.thread_domain_known=domain.completed_capacities_positive=true;
          sample.total=BoundCatalogOwnerSource(domain).catalog_root_slots;
          sample.checkedRows=CatalogOwnerProfileBinding::AllRows;
          sample.revisions[6]=history.revision=1;
          history.known=true;
          const auto settings=ComposeRuntimeTextInputRequests({64,32,0,0},true);
          require(history.Add(CatalogWorldHistory::Template,&sample,settings) &&
              !history.Add(CatalogWorldHistory::Generator,&sample,settings),"reject repeated world owner");
          sample.callbackOwners.world=reinterpret_cast<uintptr_t>(&sample);
          const auto copies=BoundCatalogRuntimeTextCopies(domain);
          binding.runtime_text_copies=copies.copies;
          binding.registry_name_threads=copies.name_threads;
          for (auto &family:binding.families) family={0,0,true,false};
          PackMergeTransition merge;
          merge.payload=800;
          merge.cacheBytes=100;
          merge.familyUpper=900;
          const auto check=[&]{return CatalogRebuildProfile::Prepare(sample,shared,merge,true);};
          const auto good=check();
          auto result=op;
          result.entry_registry=800;
          result.cache_entry_peak=100;
          require(good.retained && good.text==96 && good.Complete(result,sharedJoin)==good.retained+300,
                  "single registry and operation charge");
          for (size_t i=0;i<sample.slots.size();++i)
          {
            sample.checkedRows^=uint64_t{1}<<i;
            require(!check().retained,"missing owner");
            sample.checkedRows^=uint64_t{1}<<i;
          }
          for (size_t i=0;i<binding.families.size();++i)
          {
            binding.supplied_families^=uint64_t{1}<<i;
            require(!check().retained,"missing input");
            binding.supplied_families^=uint64_t{1}<<i;
          }
          auto changed=history;
          ++changed.diagnosticRevision;
          require(!history.Same(changed),"diagnostic owner drift");
          changed=history;
          std::swap(changed.requests[0][0],changed.requests[0][1]);
          require(!history.Same(changed),"equal total changed storage");
          history.known=false;
          require(!check().retained,"missing history");
          history.known=true;
          ++history.revision;
          require(!check().retained,"stale world");
          --history.revision;
          merge.familyUpper=SIZE_MAX;
          require(!check().retained,"profile overflow");
          merge.familyUpper=900;
          require(!good.Complete(result,0) && !good.Complete(op,sharedJoin) &&
              !CatalogRebuildProfile::Prepare(sample,shared,merge,false).retained &&
              check().retained==good.retained,"profile refusal and recovery");
        }
        for (auto &revision:entry.revisions)
        {
          ++revision;
          require(!stable.JoinedUpper(shared,entry,op),"stale owner revision");
          --revision;
        }
        for (auto &version:entry.publications.versions)
        {
          ++version;
          require(!stable.JoinedUpper(shared,entry,op),"stale publication");
          --version;
        }
        --entry.profile.supplied_families;
        require(!stable.Prepare(entry).upper,"omitted family");
        ++entry.profile.supplied_families;
        require(!stable.Prepare(entry,SIZE_MAX).upper && stable.JoinedUpper(shared,entry,op)==sharedJoin,
                "overflow and retry");
        entry.publications.sharedBase=false;
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"missing independent base");
        entry.wrappers.independentBase=60;
        const auto distinct=stable.Prepare(entry);
        require(!stable.JoinedUpper(shared,entry,op) && distinct.independentCpu==20,"changed base alias");
        distinctJoin=stable.JoinedUpper(distinct,entry,op);
        require(sharedJoin==grown+1491 && distinctJoin==sharedJoin+80,"distinct publication payloads");
        require(stable.JoinedUpper(stable.Prepare(entry,80),entry,op,80)==distinctJoin+80 &&
                !stable.JoinedUpper(stable.Prepare(entry,80),entry,op,SIZE_MAX),"progress text charge");
        require(!caller.JoinedUpper(stable.Prepare(entry),entry,op),"changed assignment payload");
        --op.coverage;
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"missing operation family");
        ++op.coverage;
        entry.callbacks=SIZE_MAX;
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"joined payload overflow");
        entry.callbacks=50;
        entry.actionPacks={};
        require(!stable.JoinedUpper(stable.Prepare(entry),entry,op),"missing pack sources");
        Probe::SetPending(app,MakeApplicationActionFixture(5,app,input));
        Probe::Completion(app)=MakeApplicationActionFixture(5,app,input);
        const auto &stored=Probe::Pending(app).target<CreateWorldMenuAction>()->packs;
        const auto &second=Probe::Completion(app).target<CreateWorldMenuAction>()->packs;
        const auto ops=app.InspectOperationStorage(packPhase,true);
        auto duplicate=ops;
        duplicate.actions[1].packs=ops.actions[0].packs;
        require(!Active::Packs(app,duplicate),"conflicting action identity");
        duplicate.actions[1].packs={};
        require(!Active::Packs(app,duplicate),"omitted pack identity");
        const auto snapshot=inspectPacks();
        require(snapshot && snapshot->Selection(&stored) && snapshot->Selection(&second) &&
            !snapshot->Selection(&input.packs),"distinct stored selections");
        const auto checkAlias=[&](const ResourcePackSelection &arg,ForwardedPackInputs forwarded,
                                  size_t expectedDistinct) {
          auto request=make(arg);
          request.outer=forwarded;
          auto obs=request.Observer();
          const auto attemptsBefore=observation::State.attempts;
          const auto sources=inspectPacks();
          require(bool(sources),"action source query");
          entry.actionPacks=*sources;
          entry.callbacks=app.InspectOperationStorage(packPhase,true).Total()+sources->executing;
          const auto prepared=request.Prepare(entry);
          const auto &start=prepared.before;
          require(prepared.upper && prepared.distinct.total==expectedDistinct,"distinct preflight");
          for (auto step:{MergeManifestPhase::ActiveAssignment,MergeManifestPhase::SortedCopy})
          {
            phase.phase=step;
            obs.before(obs.context,phase);
            obs.after(obs.context,phase,true);
          }
          const auto sum=request.JoinedUpper(prepared,entry,op);
          require(sum==expectedDistinct+entry.callbacks+1521 && observation::State.attempts==attemptsBefore,
              "unique pack owners and allocation-free join");
          aliasBytes+=start.total-expectedDistinct;
          ++aliasChecks;
        };
        const auto noArgument=initial.total-initial.borrowed;
        checkAlias(stored,{},noArgument);
        checkAlias(argument,{&second},initial.total);
        checkAlias(argument,{nullptr,&stored.Primary,&second.WorldgenOwner},initial.total);
        checkAlias(argument,{nullptr,&second.Secondary,&input.packs.WorldgenOwner},
                   initial.total+FreshStringTextBound(input.packs.WorldgenOwner));
        checkAlias(input.packs,{},make(input.packs).Storage().total);
        {
          Active executing(Probe::Pending(app),app);
          require(!snapshot->Current(),"moved action invalidates observation");
          auto nestedSlot=MakeApplicationActionFixture(6,app,input);
          Active nestedLoad(nestedSlot,app);
          checkAlias(stored,{&second},noArgument);
          checkAlias(argument,{nullptr,&stored.Secondary,&stored.WorldgenOwner},initial.total);
          require(!entry.actionPacks.Covered(entry.callbacks-1),"insufficient callback coverage");
        }
        require(!entry.actionPacks.Current(),"execution retired");
        Probe::Clear(app);
        entry.actionPacks=*inspectPacks();
        entry.callbacks=50;
        packPhase.Close();
        const auto finalProfile=stable.Prepare(entry);
        require(finalProfile.upper,"return preflight");
        normalized.Primary.reserve(400);
        require(!stable.JoinedUpper(finalProfile,entry,op),"changed return payload");
        phase.supported=false;
        require(!caller.Read(phase).total,"unsupported manifest");
        phase.supported=true;
        phase.compound=SIZE_MAX;
        require(!caller.Read(phase).total&&!caller.Read(phase).supported,"caller overflow");
      }
      Json workerText=Json::array();
      const auto baselineText=GenerationTextStorage::Read();
      require(baselineText.Fits(0) && !baselineText.temporary,"empty generation text");
      GenerationTextStorage::State parallelText;
      {
        std::array<std::optional<USettingsTextBudget>,7> credits;
        for (auto &lease:credits) lease.emplace(64);
        const auto excess=GenerationTextStorage::Read();
        require(excess.excess==1 && !excess.Fits(8),"thread copy excess");
        credits.back().reset();
        const auto six=GenerationTextStorage::Read();
        require(six.Fits(1) && six.copies==6 && six.temporary==384,"six temporary copies");
        std::thread worker([&]{
          USettingsTextBudget lease(32);
          parallelText=GenerationTextStorage::Read();
        });
        worker.join();
        require(!six.Current() && !parallelText.Current() && parallelText.threads==2 &&
            parallelText.Fits(2) && !parallelText.Fits(1) && parallelText.temporary==416,
            "worker overlap and retirement");
      }
      require(GenerationTextStorage::Read().Fits(0) && !baselineText.Current(),"generation text restored");
      for (size_t length : {0,15,16,31,32,4079,4080,4095,4096,65536})
      {
        ProceduralSettings source;
        source.SeedText.assign(length,'s');
        source.WorldGenPackId.assign(length,'p');
        source.WorldGenPresetId.assign(length,'r');
        std::string label(length,'l');
        source.SeedText.reserve(131072);
        label.reserve(131072);
        const auto bound=FreshSettingsTextBound(source)+FreshStringTextBound(label);
        auto budget=std::make_shared<UBufferAllocationBudget>(bound+1);
        auto job=std::make_shared<BufferBudgetJob>(),peer=std::make_shared<BufferBudgetJob>();
        UBufferBudgetScope scope({budget,job});
        budget->Reserve(*peer,1);
        size_t actual{};
        {
          observation::Scope measure;
          USettingsTextBudget credit(source,label);
          const auto liveText=GenerationTextStorage::Read();
          require(liveText.temporary==bound && liveText.copies==size_t(bound!=0) &&
              liveText.Fits(1),"live settings before copy");
          require(observation::State.attempts==0 && budget->UsedBytes()==bound+1,"credit before copy");
          auto copy=source;
          std::string owner;
          owner=label;
          actual=observation::State.live;
          require(actual==bound && copy.SeedText==source.SeedText && owner==label,"worker text request");
        }
        require(budget->UsedBytes()==1 && !job->reserved && GenerationTextStorage::Read().Fits(0),"worker text retired");
        bool refused=false;
        if (bound)
        {
          budget->Reserve(*peer,1);
          try { USettingsTextBudget credit(source,label); }
          catch(const UBufferBudgetExceeded &) { refused=true; }
          require(refused && budget->UsedBytes()==2 && !job->reserved && GenerationTextStorage::Read().Fits(0),"one byte short");
          budget->Release(*peer,1);
          try {
            USettingsTextBudget credit(source,label);
            observation::Scope deny(0);
            auto copy=source;
            require(false,"copy should fail");
          } catch(const std::bad_alloc &) {}
          require(budget->UsedBytes()==1 && !job->reserved && GenerationTextStorage::Read().Fits(0),"allocation refusal unwind");
          USettingsTextBudget retry(source,label);
          require(job->reserved==bound,"exact retry");
        }
        budget->Release(*peer,1);
        require(!budget->UsedBytes() && !job->reserved,"all text credits returned");
        workerText.push_back({length,bound,actual,refused});
      }
      // Isolated process, last control. Unrepresentable sums invalidate the
      // source for the rest of the process even after both leases unwind.
      {
        USettingsTextBudget nearLimit(SIZE_MAX-1),extraCredit(2);
        require(!GenerationTextStorage::Read().Fits(1),"temporary text overflow");
      }
      require(!GenerationTextStorage::Read().revision,"unknown remains unknown");
      Json receipt={{"status","PASS"},{"worker_text",workerText},{"pack_call",{base,copied,grown}},
          {"parallel_text",{parallelText.threads,parallelText.copies,parallelText.temporary}},
          {"pack_world",{worldBytes,forwardedBytes,idBytes,loadBytes}},
          {"pack_join",{sharedJoin,distinctJoin}},
          {"registry_maps",registryChecks},
          {"construction",constructionChecks},
          {"pack_aliases",{aliasChecks,aliasBytes}},
          {"preflight",{sharedJoin,distinctJoin,aliasChecks}},
          {"merge_transition",true},
          {"profile_controls",{{"rows",18},{"families",9},{"drift",true},{"recovered",true}}},
          {"outer",outer},{"nested",nested},{"query_attempts",attempts},
          {"unknown_rejected",unknown},{"exception",threw},{"successor",successor},{"retired",true}};
      std::ofstream out(argv[2]);out<<receipt.dump(2);out.close();return out?0:2;
    }
    if(argc==3&&std::string(argv[1])=="--world-inputs-palette") {
      if(std::filesystem::exists(argv[2]))return 2;RootSourceGlContext gl;
      Json receipt={{"schema","world-inputs-palette-consumer.v1"},{"status","PASS"},
        {"storage",worldgen_palette_storage_fixture::Run()},{"owners",worldgen_palette_storage_fixture::RunOwnerCensus()},
        {"compact",worldgen_palette_storage_fixture::RunCompactLayout()}};
      std::ofstream out(argv[2]);out<<receipt.dump(2)<<'\n';return out?0:2;
    }
    if(argc==3&&std::string(argv[1])=="--rigid-model-source") {
      const auto result=shared_visual_source_fixture::CheckRigidModels(argv[2]);
      Json receipt={{"schema","rigid-model-source-consumer.v1"},{"status",result.at("status")},{"rigid_model_source",result}};
      std::ofstream out(argv[2],std::ios::binary);out<<receipt.dump(2)<<'\n';out.close();return !out||result.at("status")!="PASS"?1:0;
    }
    const auto statusCatalog=shared_visual_source_fixture::CheckStatusCatalog(argc>1?argv[1]:"application-operation-storage.json");
    RootSourceGlContext gl;UWorld world(nullptr,nullptr);UCore core(nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr);UApplication application(nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr);
    auto guiGpuStorage = gui_gpu_storage_fixture::Run();
    auto report=RunApplicationOperationStorageProbe(application,core,world);Json observations=Json::array();size_t prefixes{},checks{};
    CheckOriginalCaptureTypes(nullptr,ApplicationOperationFixtureRequest(2));
    for(int variant=0;variant<3;++variant){const auto input=ApplicationOperationFixtureRequest(variant);
      for(size_t kind=1;kind<=6;++kind){
        auto prepared=MakeApplicationActionFixture(kind,application,input); // stable source input,not measured again
        size_t attempts{},selected{};
        {observation::Scope epoch;std::function<void()> fn=prepared;const auto s=InspectApplicationAction(fn,&application,true);attempts=observation::State.attempts;selected=s.Total();require(s.Supported() && selected==observation::State.live,"actual callback copy ordinary request equality");++checks;
          const auto before=observation::State.attempts;observation::State.fail_after=before;const auto query=InspectApplicationAction(fn,&application,true);
          require(query.Supported() && query.Total()==selected && observation::State.attempts==before,"action query allocate0 under persistent refusal");observation::State.fail_after=SIZE_MAX;
          void *extra=::operator new(73);require(InspectApplicationAction(fn,&application,true).Total()!=observation::State.live,"unmodeled callback allocation control");::operator delete(extra);
          std::function<void()> executing=std::move(fn);require(!fn && InspectApplicationAction(executing,&application,true).Total()==observation::State.live,"member-to-execution move retains exact owned source");executing={};require(!observation::State.live && !observation::State.blocks,"action retirement0");}
        for(size_t prefix=0;prefix<attempts;++prefix){observation::Scope epoch;std::function<void()> destination=prepared;const auto old=InspectApplicationAction(destination,&application,true);const auto before=observation::State.attempts;observation::State.fail_after=before+prefix;bool refused=false;
          try{destination=prepared;}catch(const std::bad_alloc&){refused=true;}observation::State.fail_after=SIZE_MAX;
          const auto after=InspectApplicationAction(destination,&application,true);require(refused && after.Supported() && after.target==old.target && after.Total()==old.Total() && after.Total()==observation::State.live,"refused callback replacement preserves exact old source");
          destination=prepared;require(InspectApplicationAction(destination,&application,true).Total()==observation::State.live,"same-input callback retry");destination={};require(!observation::State.live && !observation::State.blocks,"callback refusal/retry retirement0");++prefixes;}
        observations.push_back({{"variant",variant},{"kind",kind},{"attempts",attempts},{"selected",selected}});
      }
      auto warm=std::make_unique<UWorldOperationRunner>(core,world);warm->Start(input);warm.reset();size_t attempts{};
      {observation::Scope epoch;auto runner=std::make_unique<UWorldOperationRunner>(core,world);const auto cold=runner->InspectOwnedStorage(&core,&world,true);require(cold.Total()==observation::State.live,"runner cold equality");++checks;
        runner->Start(input);attempts=observation::State.attempts;require(runner->InspectOwnedStorage(&core,&world,true).Total()==observation::State.live,"runner request equality");++checks;
        const auto identity=runner->InspectOwnedStorage(&core,&world,true).packs;
        require(identity==ActionPackIdentity::Of(ApplicationOperationSourceProbe::RunnerPacks(*runner)) &&
                identity!=ActionPackIdentity::Of(input.packs),"runner identity after copying request");
        ApplicationOperationSourceProbe::PendingName(*runner,std::string(9000,'n'));ApplicationOperationSourceProbe::Fail(*runner,"Application source fixture");require(runner->InspectOwnedStorage(&core,&world,true).Total()==observation::State.live,"runner pending name/error equality");++checks;
        runner->Start(ApplicationOperationFixtureRequest(0));const auto retained=runner->InspectOwnedStorage(&core,&world,true);require(retained.supported && retained.Total()==observation::State.live && retained.requests[5]>0,"runner retains cleared buffer backing");++checks;
        const auto before=observation::State.attempts;observation::State.fail_after=before;const auto source=runner->InspectOwnedStorage(&core,&world,true);require(source.supported && before==observation::State.attempts,"runner query allocate0");observation::State.fail_after=SIZE_MAX;runner.reset();require(!observation::State.live && !observation::State.blocks,"runner selected retirement0");}
      for(size_t prefix=0;prefix<attempts;++prefix){observation::Scope epoch(prefix);bool refused=false;try{auto runner=std::make_unique<UWorldOperationRunner>(core,world);runner->Start(input);}catch(const std::bad_alloc&){refused=true;}
        observation::State.fail_after=SIZE_MAX;require(refused && !observation::State.live && !observation::State.blocks,"runner constructor/request refusal unwinds0");auto retry=std::make_unique<UWorldOperationRunner>(core,world);retry->Start(input);require(retry->InspectOwnedStorage(&core,&world,true).Total()==observation::State.live,"same-input runner retry equality");retry.reset();require(!observation::State.live && !observation::State.blocks,"runner refusal/retry retirement0");++prefixes;}
    }
    bool slot_cleared=false,successor_held=false;size_t invoked{};
    ApplicationOperationSourceProbe::SetPending(application,[&](){AllocatorSourcePhase phase(NewRootStorageEpoch(),1);slot_cleared=application.InspectOperationStorage(phase,true).actions[0].kind==ApplicationActionKind::Empty;++invoked;ApplicationOperationSourceProbe::SetPending(application,[&](){++invoked;});});
    ApplicationOperationSourceProbe::ExecutePending(application);AllocatorSourcePhase phase(NewRootStorageEpoch(),1);successor_held=application.InspectOperationStorage(phase,true).actions[0].callback.present;
    ApplicationOperationSourceProbe::ExecutePending(application);require(slot_cleared && successor_held && invoked==2,"actual move-before-invoke and newly scheduled successor preserved");
    for(size_t kind=1;kind<=4;++kind){ApplicationOperationSourceProbe::SetPending(application,MakeApplicationActionFixture(kind,application,ApplicationOperationFixtureRequest(0)));const auto source=application.InspectOperationStorage(phase,true);
      require(source.supported && static_cast<size_t>(source.actions[0].kind)==kind && application.InspectStoredActionCallbacks(true).rows[33].supported,"actual active application member source");}
    ApplicationOperationSourceProbe::Clear(application);phase.Close();require(!application.InspectOperationStorage(phase,true).supported,"actual closed application source phase");
    report["ordinary_cases"]=observations;report["ordinary_equality_checks"]=checks;report["refusal_prefixes"]=prefixes;report["query_allocate0"]=true;report["move_before_invoke_successor"]=true;report["selected_final_live"]=observation::State.live;
    report["gui_context_storage"]=CheckGuiContextRequests();
    report["gui_gpu_storage"]=std::move(guiGpuStorage);
    report["world_progress_storage"]=CheckWorldProgressRequests(application);
    report["main_menu_storage"]=CheckMainMenuRequests(application);
    report["hud_storage"]=CheckInGameHudRequests();
    report["console_storage"]=CheckConsoleRequests(argc>1?argv[1]:"application-operation-storage.json");
    report["death_screen_storage"]=CheckDeathScreenRequests(application);
    CheckDeathScreenActions();
    report["death_screen_storage"]["action_lifecycle"]=true;
    report["player_window_storage"]=CheckPlayerWindowRequests();
    report["character_page_storage"]=character_page_fixture::Run();
    report["palette_grid_storage"]=CheckPaletteGridRequests();
    report["palette_shell_storage"]=palette_shell_fixture::Run();
    report["icon_lifecycle"]=icon_lifecycle_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["character_snapshot_storage"]=character_snapshot_fixture::Run();
    report["crafting_storage"]=crafting_storage_fixture::Run();
    report["anvil_storage"]=anvil_storage_fixture::Run();
    report["worldgen_palette_storage"]=worldgen_palette_storage_fixture::Run();
    report["worldgen_palette_owner"]=worldgen_palette_storage_fixture::RunOwnerCensus();
    report["worldgen_palette_compact"]=worldgen_palette_storage_fixture::RunCompactLayout();
    report["content_preview_owner"]=shared_content_preview_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["preview_gpu_storage"]=preview_gpu_storage_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["object_icon_owner"]=object_icon_storage_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["inventory_icon_service_owner"]=inventory_icon_storage_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["inventory_icon_codec_owner"]=inventory_icon_codec_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["creature_item_icon_owner"]=creature_item_icon_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["status_catalog_owner"]=std::move(statusCatalog);
    report["shared_visual_sources"]=shared_visual_source_fixture::CheckVisualSources();
    report["actor_gpu_storage"]=actor_gpu_storage_fixture::Run(argc>1?argv[1]:"application-operation-storage.json",world);
    report["geometry_gpu_storage"]=geometry_gpu_storage_fixture::Run();
    report["effects_gpu_storage"]=effects_gpu_storage_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["flight_capture_cpu_storage"]=flight_capture_cpu_storage_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    report["compute_gpu_storage"]=compute_gpu_storage_fixture::Run();
    report["rigid_model_source"]=shared_visual_source_fixture::CheckRigidModels(argc>1?argv[1]:"application-operation-storage.json");
    report["retained_visual_assets"]=shared_visual_source_fixture::CheckRetainedVisualOwners();
    report["visual_cache_keys"]=shared_visual_source_fixture::CheckVisualCacheKeys();
    report["visual_loader_construction"]=shared_visual_source_fixture::CheckVisualLoaderConstruction(argc>1?argv[1]:"application-operation-storage.json");
    report["skeleton_mesh_construction"]=shared_visual_source_fixture::CheckSkeletonMeshConstruction();
    report["visual_file_buffers"]=shared_visual_source_fixture::CheckVisualFileBuffers(argc>1?argv[1]:"application-operation-storage.json");
    report["visual_filesystem_sources"]=shared_visual_source_fixture::CheckVisualFilesystemSource(argc>1?argv[1]:"application-operation-storage.json");
    report["item_scene_traversal"]=shared_visual_source_fixture::CheckItemSceneTraversal();
    report["shared_texture_sources"]=shared_texture_source_fixture::Run(argc>1?argv[1]:"application-operation-storage.json");
    std::ofstream file(argc>1?argv[1]:"application-operation-storage.json");file<<report.dump(2)<<'\n';require(bool(file),"application operation report write");std::cout<<report.dump()<<'\n';return 0;
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
