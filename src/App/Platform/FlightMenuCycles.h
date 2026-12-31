#pragma once

#include "App/Application.h"
#include "App/Diagnostics/DiagnosticFlightController.h"
#include "App/Platform/DesktopPlatformWindow.h"
#include "Core/Platform/WindowsMemoryCheckpoint.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string_view>

namespace cutum
{
// Multiple visits to an isolated World_261. Use the same input controller as a
// normal flight. Menu navigation and saving/loading go through the application.
class FlightMenuCycles
{
  enum class Phase { Entering, Moving, Resting, Menu, Done };
  Phase phase{Phase::Entering};
  int cycle{};
  int lastCycle{5};
  double phaseBegin{};
  double lastTick{};
  double maxMoveGap{};
  float minX{};
  uint64_t assignments{};
  uint64_t carries{};
  unsigned frames{};
  bool observedLoading{};
  std::ofstream report;
  std::string name;
  std::filesystem::path expected;
  DiagnosticFlightController motor;

  void Emit(nlohmann::json row)
  {
    row["cycle"] = cycle;
    row["warmup"] = cycle == 0;
    report << row.dump() << '\n' << std::flush;
    if (!report)
      throw std::runtime_error("menu cycle report write failed");
  }

public:
  FlightMenuCycles(const std::filesystem::path &output, const std::string &worldName,
                   std::filesystem::path folder)
      : name(worldName), expected(std::move(folder))
  {
    if (name.rfind("EngineSmoke_", 0) != 0 || name != expected.filename().string() ||
        std::filesystem::exists(output))
      throw std::runtime_error("menu cycles require a fresh isolated fixture");
    // Keep the registered QA switch's legacy 0/1 forms for five/eight
    // visits. Only an explicit count=... selects a longer measurement.
    if (const char *value = std::getenv("CUBA_FLIGHT_QA_EXTEND_MENU_CYCLES"))
    {
      const std::string_view setting(value);
      constexpr std::string_view prefix("count=");
      if (setting == "1")
        lastCycle += 3;
      else if (setting.substr(0, prefix.size()) == prefix)
      {
        const auto end = value + setting.size();
        const auto parsed = std::from_chars(value + prefix.size(), end, lastCycle);
        if (parsed.ec != std::errc{} || parsed.ptr != end || lastCycle < 5 || lastCycle > 100)
          throw std::runtime_error("expected 5 to 100 menu cycles after warmup");
      }
    }
    report.open(output);
    Emit({{"schema", "flight-menu-cycles.v1"}, {"phase", "begin"}, {"world", name},
          {"cycles_after_warmup", lastCycle}});
  }

  bool Done() const { return phase == Phase::Done; }
  // The motor route and the final stationary observation have their own
  // clocks. Budget the warmup and every menu visit before either starts.
  double VisitBudgetSeconds() const { return 120.0 * (lastCycle + 1); }

  template<class Sample, class Probe>
  void Tick(double now, UApplication &app, UWorld &world, UDesktopPlatformWindow &window,
            Sample sample, Probe probe)
  {
    if (phase == Phase::Menu)
    {
      if (app.GetState() != AppState::MainMenu)
        throw std::runtime_error("unexpected state during menu hold");
      if (now - phaseBegin < 5.0)
        return;
      auto row = sample();
      row["phase"] = "menu";
      row["held_seconds"] = now - phaseBegin;
      Emit(std::move(row));
      if (cycle == lastCycle)
      {
        phase = Phase::Done;
        app.ScheduleEnterGame();
        return;
      }
      ++cycle;
      phase = Phase::Entering;
      phaseBegin = now;
      observedLoading = false;
      app.LoadSelectedWorld(name);
      return;
    }
    if (phase == Phase::Entering && app.GetState() == AppState::Loading)
    {
      if (cycle && now - phaseBegin > 15.0 && !world.GetCooperativeSaveError().empty())
      {
        Emit({{"phase","save_error"}, {"seconds",now-phaseBegin},
              {"error",world.GetCooperativeSaveError()}});
        throw std::runtime_error("cannot advance menu cycles after repeated save error");
      }
      observedLoading = true;
      return;
    }
    if (app.GetState() != AppState::InGame)
    {
      if (phase == Phase::Entering && !observedLoading)
        return;
      throw std::runtime_error("could not enter isolated world");
    }
    auto camera = world.GetCurrentUserCamera();
    if (!camera)
      throw std::runtime_error("missing camera in menu cycle");
    const auto eye = camera->GetPosition();
    if (phase == Phase::Entering)
    {
      if (!observedLoading || !app.HasWorldSession() ||
          !std::filesystem::equivalent(world.GetWorldFolderPath(), expected))
        throw std::runtime_error("menu cycle did not load expected save");
      Emit({{"phase","entered"}, {"load_seconds",now - phaseBegin},
            {"eye",{eye.x,eye.y,eye.z}}});
      motor.SetRoute({{{21.5f,74.5f,51.2f},false,{}},
                      {{-26.5f,74.5f,51.2f},false,{}},
                      {{21.5f,74.5f,51.2f},false,{}}},false);
      assignments = camera->GetExternalPositionAssignmentCount();
      carries = camera->GetRiderCarryPositionAssignmentCount();
      phaseBegin = lastTick = now;
      phase = Phase::Moving;
      maxMoveGap = 0;
      minX = eye.x;
      frames = 0;
    }
    if (camera->GetExternalPositionAssignmentCount() != assignments ||
        camera->GetRiderCarryPositionAssignmentCount() != carries)
      throw std::runtime_error("non-motor relocation in menu cycle");
    if (phase == Phase::Moving)
    {
      ++frames;
      maxMoveGap = (std::max)(maxMoveGap, now - lastTick);
      lastTick = now;
      minX = (std::min)(minX, eye.x);
      const auto input = motor.Tick({eye, camera->GetYaw(), camera->GetPitch(), now,
            world.HasGroundSupport(eye, PlayerCapsule::Standing()),
            camera->IsOnGround() && camera->HasAnchoredFeet(), true}, probe);
      if (motor.State() == DiagnosticFlightState::Blocked)
        throw std::runtime_error("menu cycle route failed: " + motor.FailureReason());
      if (camera->GetFreeMove() != input.flying)
        camera->SetFreeMove(input.flying);
      camera->SetPlanarFreeMoveForward(true);
      camera->SetOrientation(input.yaw, input.pitch);
      window.ClearAutopilotKeys();
      window.SetAutopilotKey(KeyCode::Key_W,input.forward);
      window.SetAutopilotKey(KeyCode::Key_Space,input.up);
      window.SetAutopilotKey(KeyCode::Key_Shift,input.down);
      if (motor.State() != DiagnosticFlightState::Complete)
        return;
      window.ClearAutopilotKeys();
      Emit({{"phase","returned"}, {"frames",frames}, {"seconds",now-phaseBegin},
            {"max_gap_ms",maxMoveGap*1000.0}, {"waypoints",motor.VisitedWaypoints()},
            {"minimum_x",minX}, {"eye",{eye.x,eye.y,eye.z}}, {"relocations",0}});
      phase = Phase::Resting;
      phaseBegin = now;
      return;
    }
    if (now - phaseBegin >= 2.0)
    {
      auto row = sample();
      row["phase"] = "world";
      row["held_seconds"] = now - phaseBegin;
      Emit(std::move(row));
      app.ReturnToMainMenu();
      phaseBegin = now;
      phase = Phase::Menu;
    }
  }
};
} // namespace cutum
