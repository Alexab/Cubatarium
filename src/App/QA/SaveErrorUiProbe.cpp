#include "App/Platform/SaveErrorUiProbe.h"
#include "Core/WindowsHeaders.h"
#include "World/Persistence/SaveFailurePolicy.h"
#include "Test/GuiContextStorageFixture.h"
#include "App/Application.h"
#include "App/Core.h"
#include "App/Platform/DesktopPlatformWindow.h"
#include "App/WorldLocationLocator.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Render/Pipeline/GlStateScope.h"
#include "ThirdParty/stb_image_write.h"
#include "Test/ApplicationOperationStorageFixture.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/ChunkStorageService.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/Persistence/OwnershipSnapshot.h"
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <system_error>
#include <thread>

namespace cutum
{
// Explicit native QA only. Preserve the running application's context and use
// a fresh world plus a separate GUI context, with the real update/render/input.
void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                                UDesktopPlatformWindow &desktop)
{
  const char *output = std::getenv("CUBA_FLIGHT_QA_TERRAIN_SAVE");
  if (!output || !*output)
    return;
  namespace fs = std::filesystem;
  using Json = nlohmann::json;
  const auto root = fs::absolute(output) / "save-error-ui";
  if (fs::exists(root))
    throw std::runtime_error("Save UI probe refuses existing output");
  fs::create_directories(root);
  Json report = {{"schema", "save-error-ui-native.v1"}, {"status", "FAIL"}};
  report["hud_storage_live"] = InGameHudStorageJson(application.InspectHudStorage());
  report["console_storage_live"] = ConsoleStorageJson(application.InspectConsoleStorage());
  report["death_screen_storage_live"] = DeathScreenStorageJson(application.InspectDeathScreenStorage());
  report["player_window_storage_live"] = PlayerWindowStorageJson(application.InspectPlayerWindowStorage());
  report["palette_grid_storage_live"] = PaletteGridStorageJson(application.InspectPaletteGridStorage());
  auto require = [](bool value, const char *message)
  {
    if (!value)
      throw std::runtime_error(message);
  };
  const auto previous_world = application.World;
  const auto previous_core_world = core.WorldInstance;
  const auto previous_folder = core.ActiveWorldFolder;
  const auto previous_world_directory = core.WorldPath;
  const auto previous_config_file = core.ConfigFilePath;
  const auto previous_default_world = core.DefaultWorldName;
  const auto previous_chooser = application.SaveFolderProbeChoice;
  const auto previous_merge = core.BlockMergeRegistryInstance;
  const auto previous_state = application.State;
  const auto previous_session = application.WorldSessionActive;
  const auto previous_console = application.ConsoleOpen;
  const auto previous_palette = application.PaletteOpen;
  const auto previous_cursor = application.FreeCursor;
  const auto previous_suppress = application.SuppressConsoleToggleChar;
  const auto previous_menu = application.MainMenuScreen;
  const auto previous_progress = application.ProgressScreen;
  const auto previous_subview = application.MenuSubview;
  const auto previous_quit = application.QuitRequested;
  const auto previous_sink = application.ProgressSink;
  auto previous_gui = std::move(application.GuiContext);
  auto previous_runner = std::move(application.WorldOpRunner);
  auto previous_complete = std::move(application.WorldOpOnComplete);
  auto previous_deferred = std::move(application.PendingMenuAction);
  const int previous_close =
      application.Window ? glfwWindowShouldClose(application.Window) : 0;
  struct Restore
  {
    std::function<void()> action;
    ~Restore() { action(); }
  } restore{[&]()
            {
              application.PendingMenuAction = std::move(previous_deferred);
              application.WorldOpOnComplete = std::move(previous_complete);
              application.WorldOpRunner = std::move(previous_runner);
              application.GuiContext = std::move(previous_gui);
              application.World = previous_world;
              core.WorldInstance = previous_core_world;
              core.ActiveWorldFolder = previous_folder;
              core.WorldPath = previous_world_directory;
              core.ConfigFilePath = previous_config_file;
              core.DefaultWorldName = previous_default_world;
              application.SaveFolderProbeChoice = previous_chooser;
              core.BlockMergeRegistryInstance = previous_merge;
              application.State = previous_state;
              application.WorldSessionActive = previous_session;
              application.ConsoleOpen = previous_console;
              application.PaletteOpen = previous_palette;
              application.FreeCursor = previous_cursor;
              application.SuppressConsoleToggleChar = previous_suppress;
              application.MainMenuScreen = previous_menu;
              application.ProgressScreen = previous_progress;
              application.MenuSubview = previous_subview;
              application.QuitRequested = previous_quit;
              application.ProgressSink = previous_sink;
              if (application.Window)
                glfwSetWindowShouldClose(application.Window, previous_close);
              application.SyncCursorVisibility();
            }};
  try
  {
    report["application_operation_model"]=RunApplicationOperationStorageProbe(application,core,*application.GetWorldRootForStorage());
    const std::string world_name = "World_901";
    const auto worlds = root / "fixture-worlds";
    const auto source = worlds / world_name;
    const auto config = root / "fixture-config.json";
    auto world = std::make_shared<UWorld>(nullptr, nullptr);
    world->SetWorldName(world_name);
    world->ProceduralTemplate.MinHeight = -64;
    world->ProceduralTemplate.MaxHeight = -17;
    auto definitions = std::make_shared<UBlockDefinitionStorage>();
    BlockDefinition stone;
    stone.Physics = BlockPhysicsProfile::Solid();
    definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
    world->BlockRegistry =
        std::make_unique<UBlockRegistry>(nullptr, definitions);
    world->SetWorldFolderPath(source.string());
    UBinaryChunkSerializer codec;
    const glm::ivec3 column(0), floor(0, -4, 0), cell(1, -62, 3);
    for (int cy = -4; cy <= -2; ++cy)
    {
      glm::ivec3 coord(0, cy, 0);
      UChunk frame(coord);
      if (cy == -4)
        frame.SetBlockLocal({1, 2, 3}, 8);
      auto decoded = codec.Deserialize(
          codec.Serialize(coord, frame, *world->BlockRegistry).bytes, coord,
          *world->BlockRegistry);
      require(ApplyTerrainSliceLoad(world->BlockWorld, coord, &decoded, nullptr,
                                    {column, 1}, 1, false),
              "save UI fixture decode");
    }
    auto &storage = world->GetChunkStorage();
    require(storage.SaveTerrainColumn(column, world->BlockWorld, source.string(),
                                      *world->BlockRegistry, -17, -64),
            "save UI fixture disk base");
    world->BlockWorld.SetBlock(cell, BLOCK_AIR);
    world->ModifiedChunks.insert(floor);
    const fs::path blocker =
        UChunkStorageService::ColumnLightFilePath(source.string(), column) +
        ".tmp";
    require(fs::create_directory(blocker), "save UI owns write blocker");
    std::ofstream(blocker / "owned-blocker") << "save UI fixture";
    application.World = world;
    core.WorldInstance = world;
    core.ActiveWorldFolder = source;
    core.WorldPath = worlds;
    core.ConfigFilePath = config;
    core.DefaultWorldName = world_name;
    core.BlockMergeRegistryInstance.reset();
    application.GuiContext = std::make_unique<UGuiContext>();
    require(application.GuiContext->Initialize(application.ShaderManager,
                                               application.TextRenderer),
            "save UI context initializes");
    application.WorldSessionActive = true;
    application.MainMenuScreen = nullptr;
    application.ProgressScreen = nullptr;
    application.State = AppState::MainMenu;
    bool close_callback = false;
    WorldRunnerRequest request;
    request.op = WorldRunnerOp::Shutdown;
    request.shutdownSaveSession = true;
    request.shutdownCloseApplication = true;
    request.saveConfigAfter = false;
    application.BeginWorldOperation(request, [&]() { close_callback = true; });
    auto progress_storage = [&]() {
      const auto *screen = dynamic_cast<const UWorldProgressScreen *>(application.GuiContext->GetScreen());
      require(screen && screen == application.ProgressScreen, "native application progress binding");
      const auto source = screen->InspectOwnedStorage(*application.GuiContext, &application);
      require(source.supported, "native progress screen has a supported widget and callback graph");
      return WorldProgressStorageJson(source);
    };
    report["progress_storage_loading"] = progress_storage();
    {
      AllocatorSourcePhase phase(NewRootStorageEpoch(),1);const auto source=application.InspectOperationStorage(phase,true);
      report["unknown_completion_source"]=ApplicationOperationSourceJson(source);
      require(!source.supported && source.runner.supported && !source.actions[1].Supported(),"unknown external completion rejects while actual runner source remains supported");phase.Close();
    }
    report["loading_close_intercepted"] =
        application.TryBeginShutdownFromWindowClose();
    report["loading_close_requested_quit"] = application.QuitRequested;
    auto finish = [&]()
    {
      const auto deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(12);
      while (application.WorldOpRunner && application.WorldOpRunner->IsActive())
      {
        require(std::chrono::steady_clock::now() < deadline,
                "save UI operation bound");
        application.Update(0.0);
        std::this_thread::yield();
      }
    };
    const auto require_silent_foreground_retry = [&]()
    {
      const auto retry_by = std::chrono::steady_clock::now() + std::chrono::seconds(12);
      do
      {
        require(std::chrono::steady_clock::now() < retry_by,
                "save UI reaches the temporary write failure");
        application.Update(0.0);
        std::this_thread::yield();
      } while (world->GetCooperativeSaveError().empty() || world->HasActiveCooperativeOperation());
      const auto temporary = world->GetCooperativeSaveErrorCode();
      require(temporary && !SaveFailureNeedsNewLocation(temporary) &&
                  application.State == AppState::Loading && application.WorldOpRunner->IsActive() &&
                  !application.WorldOpRunner->HasSaveFailure() &&
                  application.ProgressSink.Get().phaseId == "save" &&
                  !application.QuitRequested && world->ModifiedChunks.count(floor),
              "temporary failure keeps the operation and neutral save progress");
    };
    require_silent_foreground_retry();
    require(!close_callback, "temporary shutdown save cannot invoke close");
    report["transient_shutdown_wait_retained"] = true;
    {
      auto previous_observer = std::move(storage.ObserveLightCapture);
      Restore restore_observer{[&]() { storage.ObserveLightCapture = std::move(previous_observer); }};
      storage.ObserveLightCapture = [&](glm::ivec3, const ColumnLightCaptureStats &) {
        throw std::system_error(std::make_error_code(std::errc::no_space_on_device),
                                "injected disk-full during shutdown save");
      };
      finish();
    }
    report["error"] = application.WorldOpRunner->ErrorMessage();
    report["close_callback_called"] = close_callback;
    report["failure_screen_retained"] =
        application.ProgressScreen &&
        application.GuiContext->GetScreen() == application.ProgressScreen;
    auto capture = [&](const char *name, int width, int height)
    {
      UGlStateScope state(kGlMaskFpViewmodel3D);
      GLuint fbo = 0, texture = 0;
      glGenFramebuffers(1, &fbo);
      glGenTextures(1, &texture);
      glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      glBindTexture(GL_TEXTURE_2D, texture);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, nullptr);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                             GL_TEXTURE_2D, texture, 0);
      require(glCheckFramebufferStatus(GL_FRAMEBUFFER) ==
                  GL_FRAMEBUFFER_COMPLETE,
              "save UI capture FBO");
      application.RenderFrame(width, height, 0.0);
      std::vector<unsigned char> pixels(size_t(width) * height * 4);
      glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE,
                   pixels.data());
      const size_t stride = size_t(width) * 4;
      for (int y = 0; y < height / 2; ++y)
        std::swap_ranges(pixels.begin() + y * stride,
                         pixels.begin() + (y + 1) * stride,
                         pixels.begin() + (height - y - 1) * stride);
      const bool saved =
          stbi_write_png((root / name).string().c_str(), width, height, 4,
                         pixels.data(), width * 4) != 0;
      glDeleteFramebuffers(1, &fbo);
      glDeleteTextures(1, &texture);
      require(saved, "save UI screenshot written");
    };
    capture("save-failure-1280.png", 1280, 720);
    require(report["failure_screen_retained"].get<bool>(),
            "save error must remain visible instead of disappearing into main "
            "menu");
    require(report["loading_close_intercepted"].get<bool>() &&
                !application.QuitRequested,
            "window close during save cannot bypass save completion");
    require(!close_callback && world->ModifiedChunks.count(floor) &&
                world->BlockWorld.GetBlock(cell) == BLOCK_AIR,
            "failed save UI retains session and suppresses close callback");
    application.Update(0.0);
    capture("save-failure-640.png", 640, 480);
    report["progress_storage_failure"] = progress_storage();
    std::function<UGuiButton *(UGuiWidget *, const char *)> find_button =
        [&](UGuiWidget *widget, const char *label) -> UGuiButton *
    {
      if (auto *button = dynamic_cast<UGuiButton *>(widget);
          button && button->GetLabel() == label)
        return button;
      for (const auto &child : widget->GetChildren())
        if (auto *found = find_button(child.get(), label))
          return found;
      return nullptr;
    };
    auto *retry = find_button(application.GuiContext->GetScreen()->GetRoot(), "Retry save");
    require(retry && retry->IsVisible() && retry->IsEnabled(),
            "save UI exposes retry button");
    require(fs::remove(blocker / "owned-blocker") && fs::remove(blocker),
            "save UI removes only owned blocker");
    const auto bounds = retry->GetBounds();
    GuiMouseEvent click;
    click.X = bounds.X + bounds.W / 2;
    click.Y = bounds.Y + bounds.H / 2;
    click.Pressed = true;
    application.GuiContext->RouteMouseDown(click);
    click.Pressed = false;
    application.GuiContext->RouteMouseUp(click);
    require(bool(application.PendingMenuAction),
            "retry click schedules action before screen destruction");
    {
      AllocatorSourcePhase phase(NewRootStorageEpoch(),1);const auto source=application.InspectOperationStorage(phase,true);
      report["pending_retry_source"]=ApplicationOperationSourceJson(source);
      require(source.supported && source.actions[0].kind==ApplicationActionKind::RetrySave,"actual mouse-scheduled retry source");phase.Close();
    }
    application.Update(0.0);
    finish();
    UBlockWorld cold;
    require(
        application.WorldOpRunner->Succeeded() && !application.QuitRequested &&
            !close_callback && application.WorldSessionActive &&
            world->ModifiedChunks.empty() &&
            storage.LoadTerrainColumn(column, cold, source.string(),
                                      *world->BlockRegistry, -17, -64) > 0 &&
            cold.GetBlock(cell) == BLOCK_AIR,
        "clicked retry persists edit without closing session");
    report["retry_via_mouse"] = true;
    require(!application.ProgressScreen &&
                !dynamic_cast<const UWorldProgressScreen *>(application.GuiContext->GetScreen()),
            "successful retry retires the active progress screen");
    report["progress_storage_retired"] = true;
    const glm::ivec3 foreground_cell(3, -62, 3);
    require(fs::create_directory(blocker), "foreground save owns a temporary write blocker");
    std::ofstream(blocker / "owned-blocker") << "temporary foreground save fixture";
    world->BlockWorld.SetBlock(foreground_cell, 8);
    world->ModifiedChunks.insert(floor);
    WorldRunnerRequest foreground;
    foreground.op = WorldRunnerOp::Save;
    foreground.saveConfigAfter = false;
    unsigned foreground_completions = 0;
    application.BeginWorldOperation(foreground, [&]() { ++foreground_completions; });
    auto *const foreground_owner = application.WorldOpRunner.get();
    require_silent_foreground_retry();
    require(foreground_completions == 0 && fs::remove(blocker / "owned-blocker") &&
                fs::remove(blocker),
            "temporary foreground save keeps its uncalled continuation");
    finish();
    UBlockWorld foreground_cold;
    require(application.WorldOpRunner.get() == foreground_owner &&
                foreground_owner->Succeeded() && foreground_completions == 1 &&
                world->ModifiedChunks.empty() &&
                storage.LoadTerrainColumn(column, foreground_cold, source.string(),
                                          *world->BlockRegistry, -17, -64) > 0 &&
                foreground_cold.GetBlock(foreground_cell) == 8,
            "automatic foreground retry completes the original save and invokes its continuation once");
    report["transient_foreground_save"] = {{"same_runner", true}, {"completions", foreground_completions},
                                            {"cold_reload_committed", true}};
    application.State = AppState::MainMenu;
    application.ShowMainMenu();
    const auto metadata = source / "world_data.json";
    auto metadata_blocker = metadata;
    metadata_blocker += ".tmp";
    const auto previous_metadata = ReadOwnershipJson(metadata);
    require(fs::create_directory(metadata_blocker), "world settings own a temporary writer blocker");
    auto view = world->GetViewSettings();
    view.ShowFpWield = !view.ShowFpWield;
    const auto packs = application.GetCurrentWorldResourcePackSelection();
    require(application.ApplyWorldSettings(packs, view) &&
                application.ApplyThrowSettings({ThrowPreset::Custom, 5}),
            "world settings accept view and throw changes together");
    const auto metadata_attempt = std::chrono::steady_clock::now();
    application.TickWorldMetadataSave(metadata_attempt);
    require(application.State == AppState::MainMenu && !application.ProgressScreen &&
                world->GetViewSettings().ShowFpWield == view.ShowFpWield &&
                world->GetThrowSettings().allowed == 5 &&
                ReadOwnershipJson(metadata) == previous_metadata &&
                fs::remove(metadata_blocker),
            "temporary metadata write refusal remains silent and preserves committed settings");
    world->BeginCooperativeSave(source.string());
    require(world->HasActiveCooperativeOperation() &&
                application.ApplyThrowSettings({ThrowPreset::Custom, 9}),
            "a newer UI setting arrives before the active save writes metadata");
    const auto metadata_retry = metadata_attempt + kSaveRetryDelay;
    application.TickWorldMetadataSave(metadata_retry - std::chrono::milliseconds(1));
    require(ReadOwnershipJson(metadata) == previous_metadata,
            "metadata retry waits for its exact deadline even after a newer edit");
    application.TickWorldMetadataSave(metadata_retry);
    const auto latest_metadata = ReadOwnershipJson(metadata);
    require(world->HasActiveCooperativeOperation() && !application.ProgressScreen &&
                latest_metadata.at("view") == view.ToJson() &&
                latest_metadata.at("throw_settings").at("allowed") == 9,
            "metadata retry persists both current settings during the ordinary cooperative save");
    UNullProgressSink metadata_sink;
    const auto metadata_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    while (!world->TickCooperativeSave(metadata_sink, 1))
    {
      require(std::chrono::steady_clock::now() < metadata_deadline,
              "ordinary save covering new settings completes");
      std::this_thread::yield();
    }
    require(world->GetCooperativeSaveError().empty() &&
                ReadOwnershipJson(metadata).at("view") == latest_metadata.at("view") &&
                ReadOwnershipJson(metadata).at("throw_settings") == latest_metadata.at("throw_settings"),
            "overlapping full save persists the latest coalesced world settings");
    report["transient_metadata_save"] = {{"silent_retry", true}, {"view_committed", true},
                                         {"latest_throw_allowed", 9}, {"overlapping_save", true}};
    auto &gui = *application.GuiContext;
    const auto paused = application.InspectMainMenuStorage();
    require(paused.supported && paused.present && paused.resume, "paused menu after save retry");
    report["main_menu_storage_paused"] = MainMenuStorageJson(paused);
    gui.NotifyViewport(1280, 720);
    const auto click_label = [&](const char *label)
    {
      auto *button = find_button(gui.GetScreen()->GetRoot(), label);
      require(button && button->IsEnabled() && button->IsVisible(), "native main menu button is active");
      const auto &rect = button->GetBounds();
      GuiMouseEvent event;
      event.X = rect.X + rect.W / 2;
      event.Y = rect.Y + rect.H / 2;
      event.Pressed = true;
      require(gui.RouteMouseDown(event), "native menu captures button press");
      event.Pressed = false;
      require(gui.RouteMouseUp(event), "native menu consumes button release");
    };
    click_label("Quit");
    const auto modal = application.InspectMainMenuStorage();
    require(modal.supported && modal.quit_dialog && modal.requested == paused.requested,
            "native quit confirmation reuses the paused menu ownership");
    report["main_menu_storage_quit_dialog"] = MainMenuStorageJson(modal);
    click_label("No");
    require(!application.InspectMainMenuStorage().quit_dialog && !application.QuitRequested,
            "native menu cancels quit");
    click_label("Resume");
    const auto resumed = application.InspectMainMenuStorage();
    require(resumed.supported && !resumed.present && application.State == AppState::InGame,
            "native resume detaches and retires the menu and its application alias");
    report["main_menu_storage_resumed"] = MainMenuStorageJson(resumed);

    const auto disk_full = std::make_error_code(std::errc::no_space_on_device);
    unsigned fault_count = 0;
    {
      auto &window = desktop.WindowManager;
      require(window.Application.get() == &application && window.Core.get() == &core &&
                  !window.AutosaveRequested && !window.AutosaveInProgress,
              "save UI fixture requires the idle flight window manager");
      const auto previous_window_world = window.World;
      const bool previous_autosave_enabled = window.AutosaveEnabled;
      const auto previous_autosave_time = window.LastAutosaveTime;
      const auto previous_retry_at = window.AutosaveRetryAt;
      const bool previous_seen_in_game = window.SeenInGameForAutosave;
      const auto previous_edit_hot_until = window.EditHotUntil;
      auto previous_observer = std::move(storage.ObserveLightCapture);
      Restore restore_autosave{[&]()
                                {
                                  storage.ObserveLightCapture = std::move(previous_observer);
                                  window.World = previous_window_world;
                                  window.AutosaveEnabled = previous_autosave_enabled;
                                  window.AutosaveRequested = false;
                                  window.AutosaveInProgress = false;
                                  window.LastAutosaveTime = previous_autosave_time;
                                  window.AutosaveRetryAt = previous_retry_at;
                                  window.SeenInGameForAutosave = previous_seen_in_game;
                                  window.EditHotUntil = previous_edit_hot_until;
                                }};
      window.World = world;
      window.AutosaveEnabled = true;
      window.EditHotUntil = {};
      const glm::ivec3 transient_cell(2, -62, 3);
      require(world->BlockWorld.GetBlock(transient_cell) == BLOCK_AIR &&
                  fs::create_directory(blocker),
              "transient autosave starts with its own temporary write blocker");
      std::ofstream(blocker / "owned-blocker") << "temporary autosave fixture";
      world->BlockWorld.SetBlock(transient_cell, 8);
      world->ModifiedChunks.insert(floor);
      unsigned capture_attempts = 0;
      storage.ObserveLightCapture = [&](glm::ivec3 captured, const ColumnLightCaptureStats &) {
        require(captured == column, "autosave writes only the isolated terrain column");
        ++capture_attempts;
      };

      window.SeenInGameForAutosave = false;
      const auto entered = std::chrono::steady_clock::now();
      const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(window.KAutosaveIntervalSec));
      window.TickAutosaveTimer(entered);
      window.TickAutosaveTimer(entered + interval - std::chrono::milliseconds(1));
      require(!window.AutosaveRequested, "autosave timer does not request early");
      const auto expired = entered + interval;
      window.TickAutosaveTimer(expired);
      require(window.AutosaveRequested, "autosave timer owns the expired request");
      report["autosave_timer_expired"] = true;
      const auto run_autosave = [&](std::chrono::steady_clock::time_point now)
      {
        window.TickBudgetedAutosave(now);
        require(window.AutosaveInProgress && !window.AutosaveRequested &&
                    world->HasActiveCooperativeOperation(),
                "window manager started the queued autosave");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
        while (window.AutosaveInProgress)
        {
          require(std::chrono::steady_clock::now() < deadline,
                  "save UI autosave operation bound");
          window.TickBudgetedAutosave(now);
          std::this_thread::yield();
        }
      };
      run_autosave(expired);
      const auto transient_error = world->GetCooperativeSaveErrorCode();
      UBlockWorld disk_before_retry;
      require(transient_error && !SaveFailureNeedsNewLocation(transient_error) &&
                  window.AutosaveRequested && capture_attempts == 1 &&
                  application.State == AppState::InGame && !application.ProgressScreen &&
                  !application.QuitRequested && world->ModifiedChunks.count(floor) &&
                  storage.LoadTerrainColumn(column, disk_before_retry, source.string(),
                                            *world->BlockRegistry, -17, -64) > 0 &&
                  disk_before_retry.GetBlock(transient_cell) == BLOCK_AIR,
              "temporary autosave failure retains the edit and its retry without showing recovery");
      require(fs::remove(blocker / "owned-blocker") && fs::remove(blocker),
              "save UI removes its temporary autosave blocker");
      const auto retry_at = expired + kSaveRetryDelay;
      window.TickBudgetedAutosave(retry_at - std::chrono::milliseconds(1));
      require(window.AutosaveRequested && !window.AutosaveInProgress && capture_attempts == 1,
              "temporary autosave observes its retry delay");
      run_autosave(retry_at);
      UBlockWorld disk_after_retry;
      require(world->GetCooperativeSaveError().empty() && world->ModifiedChunks.empty() &&
                  !window.AutosaveRequested && capture_attempts == 2 &&
                  application.State == AppState::InGame && !application.ProgressScreen &&
                  storage.LoadTerrainColumn(column, disk_after_retry, source.string(),
                                            *world->BlockRegistry, -17, -64) > 0 &&
                  disk_after_retry.GetBlock(transient_cell) == 8,
              "temporary autosave retries automatically and commits the latest edit");
      report["transient_autosave"] = {{"error_value", transient_error.value()},
                                    {"error_category", transient_error.category().name()},
                                    {"capture_attempts", capture_attempts},
                                    {"silent_retry_committed", true}};

      // The original cell still contains committed AIR. Leave a dirty stone
      // there for the fatal attempt so the two versions are distinguishable.
      world->BlockWorld.SetBlock(cell, 8);
      world->ModifiedChunks.insert(floor);
      storage.ObserveLightCapture = [&](glm::ivec3 captured, const ColumnLightCaptureStats &) {
        require(captured == column, "autosave writes only the isolated terrain column");
        ++fault_count;
        throw std::system_error(disk_full, "injected disk-full during autosave terrain capture");
      };
      window.TickAutosaveTimer(retry_at + interval);
      require(window.AutosaveRequested, "autosave timer queues the next regular attempt");
      run_autosave(retry_at + interval);
      require(!window.AutosaveRequested && !world->HasActiveCooperativeOperation() &&
                  fault_count == 1 && world->GetCooperativeSaveErrorCode() == disk_full,
              "window manager completed autosave with the injected disk-full code");
    }
    require(application.State == AppState::MainMenu &&
                application.World == world && core.WorldInstance == world &&
                core.ActiveWorldFolder == source && application.WorldSessionActive &&
                !application.QuitRequested && application.ProgressScreen &&
                application.GuiContext->GetScreen() == application.ProgressScreen,
            "fatal autosave screen retains the world and leaves gameplay");
    require(world->ModifiedChunks.count(floor) && world->BlockWorld.GetBlock(cell) == 8,
            "fatal autosave retains the latest dirty terrain edit in memory");
    UChunkStorageService disk_storage;
    UBlockWorld disk_after_failure;
    require(disk_storage.LoadTerrainColumn(column, disk_after_failure, source.string(),
                                          *world->BlockRegistry, -17, -64) > 0 &&
                disk_after_failure.GetBlock(cell) == BLOCK_AIR,
            "cold reload after fatal autosave retains the committed predecessor");
    for (const char *label : {"Retry save", "Back to menu"})
    {
      const auto *button = find_button(gui.GetScreen()->GetRoot(), label);
      require(button && button->IsEnabled() && button->IsVisible(),
              "fatal save menu exposes both recovery actions");
    }
    require(application.WantsCaptureMouse(),
            "fatal save menu captures mouse input");
    capture("disk-full-menu-1280.png", 1280, 720);
    capture("disk-full-menu-640.png", 640, 480);
    report["gui_context_storage"] = GuiContextStorageJson(application.GuiContext->InspectOwnedStorage());
    report["progress_storage_fatal"] = progress_storage();
    report["gui_context_lifecycle"] = gui_context_fixture::RunLifecycle();
    report["fatal_save_menu"] = "PASS";
    report["fatal_save_scope"] =
        "Queued WindowManager autosave with no_space_on_device injected during terrain capture";
    report["fatal_autosave"] = {{"fault_count", fault_count},
                                {"dirty_edit_retained", true},
                                {"committed_predecessor_retained", true}};
#ifdef _WIN32
    const auto choose_folder = [&](const std::optional<fs::path> &choice, bool wait_for_completion = true) {
      application.SaveFolderProbeChoice = &choice;
      Restore restore_choice{[&] { application.SaveFolderProbeChoice = previous_chooser; }};
      click_label("Choose save folder");
      AllocatorSourcePhase phase(NewRootStorageEpoch(), 1);
      const auto deferred = application.InspectOperationStorage(phase, true);
      require(deferred.supported &&
                  deferred.actions[0].kind == ApplicationActionKind::ChooseSaveFolder,
              "folder choice uses the actual mouse-scheduled recovery action");
      phase.Close();
      application.Update(0.0);
      if (wait_for_completion)
        finish();
    };
    auto *const failure_screen = application.ProgressScreen;
    choose_folder(std::nullopt);
    require(application.State == AppState::MainMenu &&
                application.ProgressScreen == failure_screen &&
                world->GetWorldFolderPath() == source.string() &&
                world->ModifiedChunks.count(floor) && !ReadWorldLocator(config, world_name),
            "picker cancellation retains the recovery screen and uncommitted world");
    report["relocation_cancelled"] = true;

    const glm::ivec3 cold_binary(3, -4, 0), cold_json(5, -4, 0);
    UChunk binary_frame(cold_binary), json_frame(cold_json);
    binary_frame.SetBlockLocal({1, 2, 3}, 8);
    json_frame.SetBlockLocal({2, 2, 3}, 8);
    UChunkStorageService write_binary;
    UChunkStorageService write_json({ChunkWriteFormat::Json, true});
    require(!world->BlockWorld.GetChunkManager().HasChunk(cold_binary) &&
                !world->BlockWorld.GetChunkManager().HasChunk(cold_json) &&
                write_binary.SaveChunk(cold_binary, binary_frame, source.string(), *world->BlockRegistry) &&
                write_json.SaveChunk(cold_json, json_frame, source.string(), *world->BlockRegistry),
            "write true nonresident legacy JSON and binary chunks to the isolated source");
    const auto extra = fs::path("extras") / "nested" / "example.dat";
    fs::create_directories((source / extra).parent_path());
    const std::string extra_bytes("copy\0bytes", 10);
    {
      std::ofstream file(source / extra, std::ios::binary);
      file.write(extra_bytes.data(), static_cast<std::streamsize>(extra_bytes.size()));
      file.close();
      require(file.good(), "write isolated unknown file");
    }
    const auto read_file = [](const fs::path &path) {
      std::ifstream input(path, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    const auto old_world_data = read_file(source / "world_data.json");
    const auto old_ownership = read_file(source / "ownership_snapshot.json");
    require(!old_world_data.empty() && !old_ownership.empty(),
            "the existing committed world and ownership metadata are present");

    const auto chosen = root / "chosen-save-folder";
    fs::create_directory(chosen);
    const auto destination = chosen / world_name;
    fs::create_directory(destination);
    std::ofstream(destination / "existing-marker") << "preserve";
    choose_folder(chosen);
    require(!application.WorldOpRunner->Succeeded() && application.WorldOpRunner->HasSaveFailure() &&
                read_file(destination / "existing-marker") == "preserve" &&
                core.GetActiveWorldFolder() == source && world->ModifiedChunks.count(floor),
            "occupied destination is refused and neither existing world is replaced");
    require(fs::remove(destination / "existing-marker") && fs::remove(destination),
            "remove only the owned destination collision fixture");
    report["relocation_destination_collision"] = true;

    auto locator_blocker = WorldLocatorFile(config, world_name);
    locator_blocker += ".tmp";
    fs::create_directories(locator_blocker.parent_path());
    require(fs::create_directory(locator_blocker), "own an actual late locator write blocker");
    world->SetChunkWriteFormat(ChunkWriteFormat::Json);
    choose_folder(chosen, false);
    auto *const relocation_owner = application.WorldOpRunner.get();
    const auto locator_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    while (relocation_owner->IsActive() && !fs::exists(destination))
    {
      require(std::chrono::steady_clock::now() < locator_deadline,
              "relocation reaches the late location write");
      application.Update(0.0);
      std::this_thread::yield();
    }
    require(relocation_owner->IsActive() && !relocation_owner->HasSaveFailure() &&
                relocation_owner->ErrorMessage().empty() &&
                application.State == AppState::Loading && application.ProgressSink.Get().phaseId == "move" &&
                core.GetActiveWorldFolder() == source && world->GetWorldFolderPath() == source.string() &&
                world->ModifiedChunks.count(floor) && world->BlockWorld.GetBlock(cell) == 8 &&
                fs::is_directory(destination) && read_file(destination / extra) == extra_bytes &&
                !ReadWorldLocator(config, world_name) &&
                read_file(source / "world_data.json") == old_world_data &&
                read_file(source / "ownership_snapshot.json") == old_ownership &&
                fs::remove(locator_blocker),
            "temporary locator refusal keeps neutral move progress and preserves the current world and edits");
    finish();
    require(application.WorldOpRunner.get() == relocation_owner && relocation_owner->Succeeded() &&
                !application.ProgressScreen &&
                application.WorldSessionActive && world->ModifiedChunks.empty() &&
                fs::equivalent(core.GetActiveWorldFolder(), destination) &&
                fs::equivalent(world->GetWorldFolderPath(), destination) &&
                ReadWorldLocator(config, world_name) == fs::canonical(destination),
            "verified relocation durably remaps and only then acknowledges the source world");
    report["relocation_late_locator_retry"] = {{"silent_retry", true}, {"same_runner", true},
                                               {"prepared_copy_retained", true}, {"ack_after_locator", true}};
    core.ActiveWorldFolder.clear();
    core.PrepareLoadWorld(world_name);
    require(fs::equivalent(core.GetActiveWorldFolder(), destination),
            "normal load preparation reopens the world through its durable location");
    UChunkStorageService cold_storage;
    UBlockWorld source_reopened, destination_reopened;
    const auto relocated = core.GetActiveWorldFolder().string();
    const auto read_column = [&](glm::ivec3 ground, UBlockWorld &target, const std::string &folder) {
      return cold_storage.LoadTerrainColumn(ground, target, folder, *world->BlockRegistry, -17, -64) > 0;
    };
    require(read_column(column, source_reopened, source.string()) &&
                source_reopened.GetBlock(cell) == BLOCK_AIR &&
                read_column(column, destination_reopened, relocated) &&
                destination_reopened.GetBlock(cell) == 8 &&
                cold_storage.DetectFormatOnDisk(relocated, floor) == ChunkDiskFormat::Json &&
                read_column({cold_binary.x, 0, cold_binary.z}, destination_reopened, relocated) &&
                destination_reopened.GetBlock({cold_binary.x * CHUNK_SIZE + 1, -62, 3}) == 8 &&
                read_column({cold_json.x, 0, cold_json.z}, destination_reopened, relocated) &&
                destination_reopened.GetBlock({cold_json.x * CHUNK_SIZE + 2, -62, 3}) == 8 &&
                read_file(destination / extra) == extra_bytes &&
                read_file(source / extra) == extra_bytes &&
                ValidOwnershipBundle(LoadOwnershipBundle(destination)) &&
                ReadOwnershipJson(destination / "world_data.json").at("world_name") == world_name,
            "cold reopen joins the new live edit, both nonresident formats, and complete world files");
    report["relocation_cold_reopen"] = {{"durable_locator", true},
                                        {"original_predecessor", true},
                                        {"live_overlay", true},
                                        {"nonresident_binary", true},
                                        {"nonresident_json", true},
                                        {"unknown_file_preserved", true},
                                        {"metadata_and_ownership_verified", true}};

    // Only the disposable relocated fixture may be damaged. Leave a separate
    // resident edit so a successful retry must persist the rest of the world.
    const glm::ivec3 bad(7, -4, -2);
    const auto damaged = fs::path(cold_storage.ChunkFilePath(relocated, bad, ChunkDiskFormat::Binary));
    const std::string bad_bytes = "damaged CCHK in disposable save UI fixture";
    require(!fs::exists(damaged) && !world->BlockWorld.GetChunkManager().HasChunk(bad),
            "isolated corrupt column is new");
    std::ofstream(damaged, std::ios::binary) << bad_bytes;
    require(read_file(damaged) == bad_bytes, "isolated damaged bytes written");
    world->BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(bad);
    world->ProceduralTemplate.AsyncChunkIo = false;
    world->BlockWorld.SetBlock(cell, BLOCK_AIR);
    world->ModifiedChunks.insert(floor);
    application.BeginWorldOperation(foreground);
    finish();
    const auto warning = world->GetCooperativeSaveError();
    const char *approve = "Quarantine damaged area and save";
    require(application.WorldOpRunner->HasSaveFailure() && application.WorldSessionActive &&
                application.ProgressScreen && world->IsCooperativeSaveBlockedByUnreadableTerrain() &&
                warning.find("(112, -32)") != std::string::npos &&
                read_file(damaged) == bad_bytes && world->ModifiedChunks.count(floor),
            "blocked save identifies one corrupt column and preserves files and edits");
    capture("quarantine-640.png", 640, 480);
    capture("quarantine-1280.png", 1280, 720);
    auto *consent = find_button(gui.GetScreen()->GetRoot(), approve);
    require(consent && consent->IsVisible() && consent->IsEnabled() &&
                !find_button(gui.GetScreen()->GetRoot(), "Choose save folder"),
            "only viable recovery options are shown");
    click_label(approve);
    require(application.PendingMenuAction.target<ApplicationQuarantineTerrainAction>() &&
                read_file(damaged) == bad_bytes, "quarantine is deferred until after dispatch");
    application.ShowFatalSaveFailure("Unrelated save error");
    application.RunPendingMenuAction();
    require(!find_button(gui.GetScreen()->GetRoot(), approve) && read_file(damaged) == bad_bytes &&
                world->ModifiedChunks.count(floor), "replaced prompt revokes queued consent");
    application.ShowFatalSaveFailure(warning);
    click_label(approve);
    application.Update(0.0);
    finish();
    const auto quarantine = fs::path(UChunkStorageService::QuarantineRoot(relocated));
    size_t copies = 0;
    for (const auto &entry : fs::recursive_directory_iterator(quarantine))
      if (entry.is_regular_file() && entry.path().filename() == damaged.filename() &&
          read_file(entry.path()) == bad_bytes)
        ++copies;
    UBlockWorld after_quarantine;
    require(application.WorldOpRunner->Succeeded() && application.WorldSessionActive &&
                !fs::exists(damaged) && copies == 1 && read_file(destination / extra) == extra_bytes &&
                world->ModifiedChunks.empty() && read_column(column, after_quarantine, relocated) &&
                after_quarantine.GetBlock(cell) == BLOCK_AIR &&
                read_column({cold_binary.x, 0, cold_binary.z}, after_quarantine, relocated) &&
                after_quarantine.GetBlock({cold_binary.x * CHUNK_SIZE + 1, -62, 3}) == 8,
            "consent moves only damaged bytes and retries the remaining save");
    report["quarantine"] = {{"warning", warning}, {"stale_click_revoked", true},
                            {"preserved_bad_files", copies}, {"other_edit_reopened", true}};

    // A preflight refusal preserves the old playable session. A direct load
    // failure after switching folders must never save that session over it.
    const std::string future_name = "World_902";
    const auto future = worlds / future_name;
    require(fs::create_directory(future), "newer-format UI fixture");
    const std::string marker = R"({"format_version":5,"storage":"binary"})";
    std::ofstream(future / "chunks.json", std::ios::binary) << marker;
    WorldRunnerRequest load;
    load.worldName = future_name;
    load.saveConfigAfter = false;
    load.op = WorldRunnerOp::SaveThenLoad;
    application.BeginWorldOperation(load);
    finish();
    const auto refusal = [&]() {
      const auto &snapshot = application.ProgressSink.Get();
      if (!application.ProgressScreen || !gui.GetScreen())
        return false;
      auto *button = find_button(gui.GetScreen()->GetRoot(), "Retry save");
      return !application.WorldOpRunner->Succeeded() && !application.WorldOpRunner->HasSaveFailure() &&
             application.ProgressScreen && snapshot.kind == WorldOperationKind::Load &&
             snapshot.errorMessage.find("newer version") != std::string::npos &&
             (!button || !button->IsVisible()) && read_file(future / "chunks.json") == marker &&
             !fs::exists(future / "world_data.json");
    };
    require(refusal() && application.WorldSessionActive &&
                !application.WorldOpRunner->FailedAfterLoadSwitch() &&
                fs::equivalent(core.GetActiveWorldFolder(), destination),
            "preflight refusal keeps original session and leaves unsupported save intact");
    capture("newer-format-640.png", 640, 480);
    // Exercise the post-switch guard even with a stale session flag.
    load.op = WorldRunnerOp::Load;
    application.BeginWorldOperation(load);
    finish();
    require(refusal() && application.WorldOpRunner->FailedAfterLoadSwitch() &&
                !application.WorldSessionActive && fs::equivalent(core.GetActiveWorldFolder(), future),
            "failed direct load never enables saving into unsupported world");
    report["newer_format"] = {{"preflight_retained_session", true},
                              {"direct_load_refused", true}, {"marker_unchanged", true}};
#endif
    report["status"] = "PASS";
  }
  catch (const std::exception &error)
  {
    report["failure"] = error.what();
  }
  std::ofstream(root / "report.json") << report.dump(2) << '\n';
}
} // namespace cutum
