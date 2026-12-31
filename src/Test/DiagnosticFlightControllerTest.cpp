#include "App/Diagnostics/AutoloadResult.h"
#include "Core/Diagnostics/DiagnosticCameraStep.h"
#include "App/Diagnostics/DiagnosticFlightController.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace cutum;

static void Expect(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

static void TestAutoloadWindowClose()
{
  const auto check = [](AutoloadResult result, int code, std::string_view reason)
  {
    Expect(result.code == code && result.reason == reason,
           "wrong autoload result after window close or predicate stop");
  };
  check(ResolveAutoloadResult("unknown", true, 215, 1000000, true, true, true),
        1, "window_closed");
  check(ResolveAutoloadResult("unknown", true, 4, 5, false, true, true),
        1, "stuck_loading");
  check(ResolveAutoloadResult("unknown", true, 0, 5, true, true, true),
        1, "stuck_loading");
  check(ResolveAutoloadResult("load_failed", true, 0, 5, false, true, true),
        1, "load_failed");
  check(ResolveAutoloadResult("load_failed", false, 0, 5, false, true, true),
        1, "load_failed");
  static_assert(!CanExportAutoloadCreatures("load_failed", 0, true));
  static_assert(!CanExportAutoloadCreatures("timeout", 3, true));
  static_assert(!CanExportAutoloadCreatures("unknown", 3, true));
  static_assert(!CanExportAutoloadCreatures("ingame_ok", 5, false));
  static_assert(CanExportAutoloadCreatures("ingame_ok", 5, true));
  check(ResolveAutoloadResult("unknown", false, 1, 5, true, true, true),
        1, "no_loading_screen");
  check(ResolveAutoloadResult("timeout", true, 4, 5, true, true, true),
        1, "timeout");
  check(ResolveAutoloadResult("ingame_ok", true, 5, 5, true, false, true),
        1, "player_drop_failed");
  check(ResolveAutoloadResult("ingame_ok", true, 5, 5, true, true, false),
        1, "hardcore_death_failed");
  check(ResolveAutoloadResult("ingame_ok", true, 5, 5, false, true, true),
        0, "ingame_ok");
}

static DiagnosticSegmentState Clear(glm::vec3, glm::vec3)
{
  return DiagnosticSegmentState::Clear;
}

static void Step(DiagnosticFlightController &bot,
                 DiagnosticFlightObservation &o,
                 const DiagnosticFlightController::SegmentProbe &probe)
{
  o.time += 0.05;
  const auto action = bot.Tick(o, probe);
  o.yaw = action.yaw;
  o.pitch = action.pitch;
  const glm::vec3 before = o.position;
  if (action.forward)
    o.position += glm::vec3(std::cos(glm::radians(action.yaw)), 0.0f,
                            std::sin(glm::radians(action.yaw))) *
                  0.15f;
  if (action.up)
    o.position.y += 0.15f;
  if (action.down)
    o.position.y -= 0.15f;
  if (before != o.position)
    Expect(probe(before, o.position) == DiagnosticSegmentState::Clear,
           "controller tried moving into a blocked or unknown segment");
}

int main()
{
  TestAutoloadWindowClose();
  Expect(!DiagnosticCameraStepActive, "optical step must default off");
  {
    ScopedDiagnosticAnimation inactive(true, 12);
    Expect(SampleAnimationSeconds(5.0f) == 5.0f, "ordinary animation changed");
    ScopedDiagnosticCameraStep step(true);
    {
      ScopedDiagnosticAnimation sample(true, 12);
      Expect(SampleAnimationSeconds(5.0f) == 7.0f, "incorrect capture animation phase");
    }
    Expect(SampleAnimationSeconds(5.0f) == 5.0f, "animation escaped capture");
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 6, 0}, true}}, true);
    DiagnosticFlightObservation o{{22, -58, 51}, 180, 4, 0, false};
    bot.Tick(o, Clear);
    o.time = 0.01;
    const auto turn = bot.Tick(o, Clear);
    Expect(turn.pitch > 0 && !turn.up && !turn.down, "wait for level vertical input");
    o.pitch = turn.pitch;
    o.time = 0.1;
    const auto rise = bot.Tick(o, Clear);
    Expect(rise.pitch == 0 && rise.up && !rise.forward, "rise on level input only");
  }
  Expect(!DiagnosticCameraStepActive, "optical step escaped flight scope");
  Expect(!DiagnosticSteadyViewsActive, "steady views must default off");
  {
    ScopedDiagnosticSteadyViews steady(true);
    ScopedDiagnosticAnimation sample(true, 4);
    Expect(SampleAnimationSeconds(9.0f) == 3.0f, "steady views fix the animation phase");
  }
  Expect(!DiagnosticSteadyViewsActive, "steady views escaped flight scope");
  for (const auto state : {DiagnosticSegmentState::Clear, DiagnosticSegmentState::Blocked})
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{10, 20, 30}, true}, {{40, 20, 30}, false}}, false);
    DiagnosticFlightObservation o{{10.3f, 20.2f, 29.8f}, 0, 0, 0, false};
    const auto probe = [state](glm::vec3, glm::vec3) { return state; };
    Expect(!bot.Tick(o, probe).atViewpoint, "no viewpoint before the inspection");
    o.time = 0.01;
    const auto look = bot.Tick(o, probe);
    Expect(look.viewpoint == glm::vec3(10, 20, 30), "the viewpoint is the waypoint");
    Expect(look.atViewpoint == (state == DiagnosticSegmentState::Clear),
           "the viewpoint is offered only over a clear path");
    Expect(!look.capture, "a capture waits for the view to settle");
  }
  for (const bool yaw_limited : {false, true})
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{0,0,0}, true}}, true);
    DiagnosticFlightObservation o{{21,74,51}, -43.75f, -45, 0, false};
    bot.Tick(o, Clear);
    // Inside the two-degree settling window, but a short tick cannot finish.
    if (yaw_limited) o.yaw -= 1.0f;
    else o.pitch += 1.0f;
    int captured = 0;
    for (int tick = 0; tick < 2000 && !bot.VisitedWaypoints(); ++tick)
    {
      const double dt = tick % 3 == 0 ? .003 : .019;
      o.time += dt;
      auto command = bot.Tick(o, Clear);
      Expect(std::abs(command.yaw-o.yaw) <= 180*dt+.0001 &&
             std::abs(command.pitch-o.pitch) <= 90*dt+.0001,
             "inspection exceeded turn rate");
      if (command.capture)
      {
        Expect(tick > 0 && command.captureId == captured &&
               command.yaw == -43.75f + 90*(captured/3) &&
               command.pitch == -45 + 45*(captured%3),
               "inspection captured an unfinished turn");
        ++captured;
      }
      o.yaw = command.yaw;
      o.pitch = command.pitch;
    }
    Expect(captured == 12 && bot.VisitedWaypoints() == 1,
           "variable tick panorama did not finish");
  }
  {
    DiagnosticFlightController bot;
    DiagnosticFlightWaypoint point{{22, -44.88f, 51}, true};
    point.inspectionTargets = {{22, -49.5f, 51}, {21.5f, -49.1f, 51}};
    bot.SetRoute({point}, false);
    // Retained AIR-hole native return stopped here under the general 0.65
    // arrival sphere, outside the one-voxel opening. The left wall was hidden.
    DiagnosticFlightObservation o{{21.4832f, -44.6193f, 51}, 0, 0, 0, false};
    const auto approach = bot.Tick(o, Clear);
    Expect(bot.State() == DiagnosticFlightState::Travel && approach.forward &&
               !approach.capture,
           "targeted inspection must approach within the horizontal motor "
           "dead zone before capturing a one-voxel opening");
    for (int tick = 0;
         tick < 1600 && bot.State() != DiagnosticFlightState::Complete; ++tick)
      Step(bot, o, Clear);
    Expect(bot.State() == DiagnosticFlightState::Complete &&
               std::abs(o.position.x - 22) <= .35f &&
               bot.InspectionCaptureCount() == 14,
           "targeted inspection must converge by motor without stalling or "
           "losing its panorama and target captures");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 0, 0}, true}, {{3, 5, 0}, false}}, true);
    DiagnosticFlightObservation o{{22, -46.88f, 51}, 180, 0, 0, true, true};
    for (int tick = 0; tick < 800 && bot.VisitedWaypoints() == 0; ++tick)
    {
      o.time += .05;
      const auto action = bot.Tick(o, Clear);
      Expect(!action.up && !action.down && !action.forward,
             "grounded observation must not jump or move before inspection "
             "completes");
      o.yaw = action.yaw;
      o.pitch = action.pitch;
    }
    Expect(bot.VisitedWaypoints() == 1 && bot.InspectionCaptureCount() == 12,
           "grounded first waypoint completes its actual stable panorama");
    o.time += .05;
    const auto depart = bot.Tick(o, Clear);
    Expect(
        bot.State() == DiagnosticFlightState::Takeoff && !depart.flying,
        "departing the grounded inspection starts the normal walking takeoff");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({}, true);
    DiagnosticFlightObservation o{{0, -48, 0}, 0, 0, 0, true};
    const auto action = bot.Tick(o, Clear);
    Expect(
        bot.State() == DiagnosticFlightState::Complete && !action.forward &&
            !action.up && !action.down && !action.capture &&
            bot.VisitedWaypoints() == 0,
        "empty startup observation must complete without movement or capture");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 5, 0}, false}}, true);
    DiagnosticFlightObservation o{{0, -48, 0}, 0, 0, 0, true};
    const auto jump = bot.Tick(o, Clear);
    Expect(
        !jump.flying && !jump.up && !jump.forward,
        "takeoff enters walking with jump released until the motor is ready");
    o.walkingReady = true;
    o.time = 0.11;
    Expect(bot.Tick(o, Clear).up,
           "a ready walking motor may receive a fresh jump press");
    o.position.y += 0.6f;
    o.grounded = false;
    o.time = 0.2;
    Expect(bot.Tick(o, Clear).flying, "airborne jump may enter flight");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 5, 0}, false}}, true);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, true};
    o.walkingReady = true;
    for (int i = 0; i < 120; ++i)
    {
      o.time += 0.05;
      bot.Tick(o, Clear);
    }
    Expect(bot.State() == DiagnosticFlightState::Blocked &&
               bot.FailureReason() == "takeoff_blocked",
           "a ceiling must not cause infinite jump attempts");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{8, 2, 0}, false}}, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, false};
    const auto wall = [](glm::vec3 from, glm::vec3 to)
    {
      for (int i = 1; i <= 32; ++i)
      {
        const glm::vec3 p =
            from + (to - from) * (static_cast<float>(i) / 32.0f);
        if (p.x > 3.0f && p.x < 4.5f && p.y < 4.5f)
          return DiagnosticSegmentState::Blocked;
      }
      return DiagnosticSegmentState::Clear;
    };
    for (int i = 0; i < 1200 && bot.State() != DiagnosticFlightState::Complete;
         ++i)
      Step(bot, o, wall);
    Expect(bot.State() == DiagnosticFlightState::Complete,
           "3D local planner must fly over a wall rather than relocate");
    Expect(bot.PlanAttempts() > 0 &&
               bot.PlanExpansions() <= bot.PlanAttempts() * 256,
           "planner expansion budget must be enforced");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{8, 2, 0}, false}}, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, false};
    const auto unknown = [](glm::vec3, glm::vec3)
    { return DiagnosticSegmentState::Unknown; };
    for (int i = 0; i < 400; ++i)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, unknown);
      Expect(!action.forward && !action.up && !action.down,
             "unknown terrain must not be traversed");
    }
    Expect(bot.State() == DiagnosticFlightState::Blocked &&
               bot.FailureReason() == "streaming_dependency_timeout",
           "unknown terrain needs a bounded explicit failure");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 2, 0}, true}}, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, false};
    for (int i = 0; i < 1000 && bot.State() != DiagnosticFlightState::Complete;
         ++i)
      Step(bot, o, Clear);
    Expect(bot.State() == DiagnosticFlightState::Complete &&
               bot.VisitedWaypoints() == 1,
           "stationary twelve-direction inspection must finish");
    Expect(o.position == glm::vec3(0, 2, 0),
           "inspection must not move the camera");
    Expect(bot.InspectionCaptureCount() == 12,
           "each stable inspection direction must request its own capture");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 2, 0}, true}}, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 12, -45, 0, false};
    bot.Tick(o, Clear);
    o.captureReady = false;
    for (int i = 0; i < 400; ++i)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, Clear);
      Expect(!action.capture && !action.forward && !action.up && !action.down &&
                 action.yaw == o.yaw && action.pitch == o.pitch,
             "full capture pipeline must hold pose without issuing IDs or "
             "movement");
    }
    Expect(bot.InspectionCaptureCount() == 0 && bot.VisitedWaypoints() == 0,
           "encoder backpressure must not complete an unrecorded inspection");
    o.captureReady = true;
    bool blocked_after_capture = false;
    for (int i = 0; i < 1400 && bot.State() != DiagnosticFlightState::Complete;
         ++i)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, Clear);
      o.yaw = action.yaw;
      o.pitch = action.pitch;
      if (action.capture && !blocked_after_capture)
      {
        Expect(action.captureId == 0, "first admitted capture retains ID zero");
        const auto count = bot.InspectionCaptureCount();
        const auto yaw = o.yaw;
        const auto pitch = o.pitch;
        o.captureReady = false;
        for (int stalled = 0; stalled < 100; ++stalled)
        {
          o.time += .05;
          const auto held = bot.Tick(o, Clear);
          Expect(
              !held.capture && held.yaw == yaw && held.pitch == pitch &&
                  bot.InspectionCaptureCount() == count,
              "pending capture must not be duplicated or lose its stable pose");
        }
        o.captureReady = true;
        blocked_after_capture = true;
      }
    }
    Expect(blocked_after_capture &&
               bot.State() == DiagnosticFlightState::Complete &&
               bot.InspectionCaptureCount() == 12,
           "inspection resumes after capacity recovery and captures every view "
           "once");
  }

  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 0, 0}, true, {{2, -7.5f, 0}}}}, true);
    DiagnosticFlightObservation o{{22, -36, 51}, 180, 0, 0, false};
    bool targeted_capture = false;
    for (int i = 0; i < 1200 && bot.State() != DiagnosticFlightState::Complete;
         ++i)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, Clear);
      Expect(!action.forward && !action.up && !action.down,
             "targeted inspection must remain stationary");
      if (action.capture && action.captureId == 12)
      {
        const glm::vec3 direction(std::cos(glm::radians(action.pitch)) *
                                      std::cos(glm::radians(action.yaw)),
                                  std::sin(glm::radians(action.pitch)),
                                  std::cos(glm::radians(action.pitch)) *
                                      std::sin(glm::radians(action.yaw)));
        Expect(glm::dot(direction, glm::normalize(glm::vec3(2, -7.5f, 0))) >
                   0.999f,
               "relative inspection target must translate once and aim at its "
               "world point");
        targeted_capture = true;
      }
      o.yaw = action.yaw;
      o.pitch = action.pitch;
    }
    Expect(targeted_capture && bot.State() == DiagnosticFlightState::Complete &&
               bot.InspectionCaptureCount() == 13,
           "panorama plus target must produce thirteen stable captures and "
           "complete");
  }
  {
    for (const bool previously_held : {false, true})
    {
      DiagnosticFlightController bot;
      bot.SetRoute({{{0, 5, 0}, false}}, true);
      DiagnosticFlightObservation o{{0, -58.88f, 0}, 0, 0, 0, true};
      bool held = previously_held;
      bool jumped = false;
      for (int i = 0; i < 60; ++i)
      {
        o.time += 0.05;
        // Physical standing becomes ready after geometric support is known.
        o.walkingReady = !jumped && i >= 20;
        const auto action = bot.Tick(o, Clear);
        if (!o.walkingReady && o.grounded)
          Expect(!action.up,
                 "pending standing pose must not consume a jump edge");
        if (!action.flying && action.up && !held && o.walkingReady)
        {
          o.position.y += 0.6f;
          o.grounded = false;
          jumped = true;
        }
        held = action.up;
        if (jumped && action.flying)
          break;
      }
      Expect(jumped && bot.State() == DiagnosticFlightState::Travel,
             "fresh jump after delayed motor readiness must enter flight "
             "without relocation");
    }
    DiagnosticFlightController bot;
    bot.SetRoute({{{0, 5, 0}, false}}, true);
    DiagnosticFlightObservation o{{0, -58.88f, 0}, 0, 0, 0, true};
    for (int i = 0; i < 100; ++i)
    {
      o.time += 0.05;
      bot.Tick(o, Clear);
    }
    Expect(bot.State() == DiagnosticFlightState::Blocked &&
               bot.FailureReason() == "walking_pose_not_ready",
           "missing motor readiness must have its own bounded failure");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{8, 2, 0}, false}}, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, false};
    const auto unknown = [](glm::vec3, glm::vec3)
    { return DiagnosticSegmentState::Unknown; };
    for (int tick = 0; tick < 60; ++tick)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, unknown);
      Expect(!action.forward && !action.up && !action.down,
             "temporary Unknown must hold the motor");
    }
    for (int tick = 0; tick < 300 &&
                       bot.State() != DiagnosticFlightState::Complete; ++tick)
      Step(bot, o, Clear);
    Expect(bot.State() == DiagnosticFlightState::Complete,
           "terrain arrival must recover through normal motor movement");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{8, 2, 0}, false}}, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, false};
    for (int tick = 0; tick < 420 &&
                       bot.State() != DiagnosticFlightState::Blocked; ++tick)
    {
      o.time += 0.05;
      // Streaming availability flickers, but the physical motor never moves.
      const auto probe = [&](glm::vec3, glm::vec3)
      { return (static_cast<int>(o.time) % 2 == 0)
                   ? DiagnosticSegmentState::Unknown
                   : DiagnosticSegmentState::Clear; };
      bot.Tick(o, probe);
    }
    Expect(bot.State() == DiagnosticFlightState::Blocked,
           "availability flicker without physical progress must terminate");
    Expect(bot.PlanAttempts() <= 20 &&
               bot.PlanExpansions() <= bot.PlanAttempts() * 256,
           "non-progress recovery must have bounded planning work");
    for (int tick = 0; tick < 20; ++tick)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, Clear);
      Expect(bot.State() == DiagnosticFlightState::Blocked &&
                 !action.forward && !action.up && !action.down && !action.capture,
             "terminal blocked state must not resume motor or capture commands");
    }
  }
  {
    for (const bool enclosed : {false, true})
    {
      DiagnosticFlightController bot;
      bot.SetRoute({{{8, 2, 0}, false}}, false);
      DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, false};
      const auto probe = [&](glm::vec3, glm::vec3)
      { return enclosed ? DiagnosticSegmentState::Blocked
                        : DiagnosticSegmentState::Clear; };
      for (int tick = 0; tick < 130 &&
                         bot.State() != DiagnosticFlightState::Blocked; ++tick)
      {
        o.time += 0.05;
        bot.Tick(o, probe);
      }
      Expect(bot.State() == DiagnosticFlightState::Blocked &&
                 bot.FailureReason() == (enclosed ? "no_safe_local_path"
                                                 : "movement_stalled"),
             "enclosure and a stalled motor must have bounded distinct failures");
    }
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{8, 2, 0}, false}}, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, false};
    const auto unknown = [](glm::vec3, glm::vec3)
    { return DiagnosticSegmentState::Unknown; };
    for (int tick = 0; tick < 200; ++tick)
    {
      o.time += 0.05;
      bot.Tick(o, unknown);
    }
    // Real observed progress starts a new bounded recovery interval.
    o.position.x += 0.3f;
    for (int tick = 0; tick < 200; ++tick)
    {
      o.time += 0.05;
      bot.Tick(o, unknown);
    }
    Expect(bot.State() != DiagnosticFlightState::Blocked,
           "actual motor progress must reset the recovery deadline");
    for (int tick = 0; tick < 300 &&
                       bot.State() != DiagnosticFlightState::Complete; ++tick)
      Step(bot, o, Clear);
    Expect(bot.State() == DiagnosticFlightState::Complete,
           "progressing recovery must retain a usable route");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{8, 2, 0}, true}}, false, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, true, true};
    for (int tick = 0; tick < 1200 &&
                       bot.State() != DiagnosticFlightState::Complete; ++tick)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, Clear);
      Expect(!action.flying && !action.up && !action.down,
             "surface route must retain walking motor without jump or vertical input");
      o.yaw = action.yaw;
      o.pitch = action.pitch;
      if (action.forward)
        o.position += glm::vec3(std::cos(glm::radians(action.yaw)), 0,
                                std::sin(glm::radians(action.yaw))) * 0.15f;
    }
    Expect(bot.State() == DiagnosticFlightState::Complete &&
               bot.InspectionCaptureCount() == 12 && o.position.y == 2,
           "walking route must reach the point and complete its panorama");
  }
  {
    DiagnosticFlightController bot;
    bot.SetRoute({{{8, 2, 0}, false}}, false, false);
    DiagnosticFlightObservation o{{0, 2, 0}, 0, 0, 0, true, true};
    // A wall with no horizontal way around can be flown over, but the walking
    // planner must never fabricate a vertical detour or free-move transition.
    const auto enclosure = [](glm::vec3 from, glm::vec3 to)
    { return std::abs(to.y - from.y) > .001f
                 ? DiagnosticSegmentState::Clear
                 : DiagnosticSegmentState::Blocked; };
    for (int tick = 0; tick < 140; ++tick)
    {
      o.time += 0.05;
      const auto action = bot.Tick(o, enclosure);
      Expect(!action.flying && !action.up && !action.down && !action.forward,
             "walking enclosure cannot be bypassed by switching to flight");
    }
    Expect(bot.State() == DiagnosticFlightState::Blocked &&
               bot.FailureReason() == "no_safe_local_path",
           "walking planner must report a bounded horizontal enclosure");
  }
  return EXIT_SUCCESS;
}
